/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Wine 1305: the server's timer over real trees whose every entry costs what it costs on the console (22 us). How long
 * one tick holds the server, with several small trees and a large one, and whether changes are still seen. */
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
struct list { struct list *next, *prev; };
#define LIST_INIT(l) { &(l), &(l) }
#define LIST_ENTRY(e, type, field) ((type *)((char *)(e) - offsetof(type, field)))
#define LIST_FOR_EACH_ENTRY(c, l, type, field) for (c = LIST_ENTRY((l)->next, type, field); &c->field != (l); c = LIST_ENTRY(c->field.next, type, field))
static struct list *list_head(struct list *l) { return l->next == l ? NULL : l->next; }
static int list_empty(struct list *l) { return l->next == l; }
static unsigned list_count(struct list *l) { unsigned n = 0; for (struct list *p = l->next; p != l; p = p->next) n++; return n; }
static void list_remove(struct list *e) { e->next->prev = e->prev; e->prev->next = e->next; }
static void list_add_tail(struct list *l, struct list *e) { e->prev = l->prev; e->next = l; l->prev->next = e; l->prev = e; }
typedef long long timeout_t;
#define TIMEOUT_INFINITE 0x7fffffffffffffffLL
struct timeout_user { int unused; };
struct poll_item { char *path; mode_t mode; off_t size; };
struct dir { int fd, subtree, changes; };
struct poll_slice { DIR *stream; char *base, *directory; const char *relative; struct poll_item *items;
    unsigned count, capacity, cursor, depth; long long work_us, peak_us; unsigned turns; };
struct poll_watch { struct list entry; struct dir *dir; struct poll_item *items; unsigned count, listed; timeout_t interval, due;
    unsigned cookie, queued_bytes, overflow, usb, noisy_scans; struct poll_slice *slice; int vnode; };
static struct poll_watch *poll_owner;
static struct list poll_watches = LIST_INIT(poll_watches);
static struct timeout_user *poll_timer, timer;
static timeout_t poll_timer_when, current_time;
#define PW_DIR_POLL_TICKS_PER_SEC 10000000LL
#define PW_DIR_POLL_MIN_INTERVAL (PW_DIR_POLL_TICKS_PER_SEC / 40)
#define PW_DIR_POLL_MAX_INTERVAL (2 * PW_DIR_POLL_TICKS_PER_SEC)
#define POLL_MAX_DEPTH 32
#define POLL_MAX_ITEMS 200000u
static long long now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }
static int slow_stat(const char *path, struct stat *st) { const long long to = now_ns() + 22000; int r = lstat(path, st); while (now_ns() < to) {} return r; }
#define lstat slow_stat
static const char *names[4];
static const char *get_fd_unix_name(int fd) { return names[fd]; }
static int pw_dir_poll_incomplete(int e) { return e == EMFILE || e == ENFILE || e == ENOMEM; }
static long long pw_dir_poll_interval(long long us) { long long w = us * 80; return w < PW_DIR_POLL_MIN_INTERVAL ? PW_DIR_POLL_MIN_INTERVAL : w > PW_DIR_POLL_MAX_INTERVAL ? PW_DIR_POLL_MAX_INTERVAL : w; }
static long long pw_dir_poll_budget_us(int on, const char *v) { (void)v; return on ? 1000 : -1; }
static int ps5_dir_watch_enabled(void) { return 0; }
static int pw_dir_poll_stop(unsigned listed, long long us, long long budget) { return listed && budget >= 0 && us >= budget; }
static timeout_t pw_dir_poll_next(timeout_t now, timeout_t earliest, int left) { timeout_t w = left ? now + PW_DIR_POLL_MIN_INTERVAL : earliest; return w; }
static void remove_timeout_user(struct timeout_user *u) { (void)u; }
static struct timeout_user *add_timeout_user(timeout_t when, void (*f)(void *), void *p) { (void)when; (void)f; (void)p; return &timer; }
static void grab_object(void *o) { (void)o; }
static void release_object(void *o) { (void)o; }
static void poll_free_items(struct poll_item *it, unsigned n) { while (n) free(it[--n].path); free(it); }
static int poll_add_item(struct poll_item **it, unsigned *n, unsigned *size, const char *path, const struct stat *st)
{ if (*n == *size) { *size = *size ? *size * 2 : 32; *it = realloc(*it, *size * sizeof(**it)); assert(*it); }
  (*it)[(*n)++] = (struct poll_item){ strdup(path), st->st_mode, st->st_size }; return 1; }
static int poll_compare(const void *a, const void *b) { return strcmp(((const struct poll_item *)a)->path, ((const struct poll_item *)b)->path); }
static void poll_compare_lists(struct dir *d, const struct poll_item *a, unsigned n, const struct poll_item *b, unsigned m)
{ if (n != m) { d->changes++; return; } for (unsigned i = 0; i < n; i++) if (strcmp(a[i].path, b[i].path) || (!S_ISDIR(a[i].mode) && a[i].size != b[i].size)) { d->changes++; return; } }
static int poll_list(struct dir *dir, struct poll_item **items, unsigned *count)
{   /* one level of folders is enough here; the cost is the entries' */
    char p[600]; unsigned size = 0; struct stat st; DIR *d = opendir(names[dir->fd]); struct dirent *e; assert(d); *items = NULL; *count = 0;
    while ((e = readdir(d))) { if (e->d_name[0] == '.') continue; snprintf(p, sizeof p, "%s/%s", names[dir->fd], e->d_name); if (!lstat(p, &st)) poll_add_item(items, count, &size, e->d_name, &st); }
    closedir(d); qsort(*items, *count, sizeof(**items), poll_compare); return 0;
}
static long long poll_elapsed_us(const struct timespec *s) { struct timespec n; clock_gettime(CLOCK_MONOTONIC, &n); return ((n.tv_sec - s->tv_sec) * 1000000000LL + n.tv_nsec - s->tv_nsec) / 1000; }
#include "watch-small.h"
static void make(const char *name, int n) { char p[300]; mkdir(name, 0755); for (int i = 0; i < n; i++) { snprintf(p, sizeof p, "%s/f%05d", name, i); FILE *f = fopen(p, "w"); assert(f); fclose(f); } }
int main(int argc, char **argv)
{
    static const int size[4] = { 600, 300, 40, 5000 };
    static char base[4][400]; static struct dir d[4]; static struct poll_watch w[4];
    (void)argc; setenv("PW_CEF_BUDGET", "1", 1);
    for (int i = 0; i < 4; i++) { snprintf(base[i], sizeof base[i], "%s/t%d", argv[1], i); make(base[i], size[i]); names[i] = base[i]; d[i] = (struct dir){ i, 0, 0 }; w[i].dir = &d[i]; list_add_tail(&poll_watches, &w[i].entry); poll_watch_list(&w[i]); assert(w[i].count == (unsigned)size[i]); }
    long long held = 0, worst = 0, began = now_ns(); unsigned over = 0, ticks = 0; int touched = 0;
    /* three seconds of the server's life; its clock is the real one */
    for (;;) {
        const long long at = now_ns() - began; current_time = at / 100; if (at > 3000000000LL) break;
        if (at > 1000000000LL && !touched) { touched = 1; for (int i = 0; i < 4; i++) { char p[500]; snprintf(p, sizeof p, "%s/f00007", base[i]); FILE *f = fopen(p, "w"); fputs("x", f); fclose(f); } }
        if (poll_timer && poll_timer_when > current_time) { usleep(200); continue; }
        const long long from = now_ns(); poll_tick(NULL); const long long us = (now_ns() - from) / 1000; held += us; ticks++; if (us > worst) worst = us; if (us > 5333) over++;
    }
    printf("held %lld ms of 3000, worst %lld us, over a grain %u of %u ticks, changes %d %d %d %d\n", held / 1000, worst, over, ticks, d[0].changes, d[1].changes, d[2].changes, d[3].changes);
    for (int i = 0; i < 4; i++) assert(d[i].changes == 1);
    if (!strcmp(argv[2], "after")) assert(worst < 5333 * 2 && over * 50 < ticks); else assert(over > 5);
    return 0;
}
