/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_LIBRARY_SEARCH_H
#define PS5PCGL_LIBRARY_SEARCH_H
#include <stdint.h>
#include <stddef.h>
#define SEARCH_MAX_BYTES 128
#define SEARCH_MAX_CHARACTERS 64
#define SEARCH_KEY_COUNT 55
#define SEARCH_SPACE 50
#define SEARCH_DELETE 51
#define SEARCH_CLEAR 52
#define SEARCH_APPLY 53
#define SEARCH_CANCEL 54
/* cursor: caret as a byte offset on a UTF-8 character boundary (docs/TEXT_INPUT.md); shift: one-shot capital of the next key. */
typedef struct {char draft[SEARCH_MAX_BYTES+1];int limited;unsigned cursor;uint8_t shift;} SearchEditor;
int search_query_valid(const char *query);
unsigned search_characters(const char *query);
int search_name_compare(const char *left,const char *right);
typedef struct {uint32_t needle[SEARCH_MAX_CHARACTERS];unsigned prefix[SEARCH_MAX_CHARACTERS],length;} SearchPattern;
int search_pattern_init(SearchPattern *pattern,const char *query);
int search_pattern_matches(const char *name,const SearchPattern *pattern);
int search_name_matches(const char *name,const char *query);
const char *search_key_label(unsigned key);
void search_editor_begin(SearchEditor *editor,const char *query);
int search_editor_key(SearchEditor *editor,unsigned key);
void search_query_trim(char *query);
/* On-screen text keyboard of the game profile (launch arguments, [debug] env): the search keyboard's
 * layout (50 character keys 5x10, action row SEARCH_SPACE..SEARCH_CANCEL with SEARCH_APPLY = "Zapisz")
 * over three pages (triangle): abc, ABC, symbols and Polish letters. Byte limit per field. */
#define TEXT_EDITOR_BYTES 511
#define TEXT_PAGES 3
typedef struct {char draft[TEXT_EDITOR_BYTES+1];unsigned limit;uint8_t page,limited;int error;unsigned cursor;uint8_t shift;} TextEditor;
const char *text_key_label(unsigned page,unsigned key);   /* key < SEARCH_KEY_COUNT; actions as search_key_label (53 "Zapisz") */
void text_editor_begin(TextEditor *editor,const char *text,unsigned limit);
/* Character / space / delete / clear keys; APPLY and CANCEL do nothing here. 0, 1 limit reached, -1 invalid key. */
int text_editor_key(TextEditor *editor,unsigned key);
void text_editor_page(TextEditor *editor);                 /* next page */
void text_editor_set(TextEditor *editor,const char *text); /* replace the draft (cut at the limit on a character boundary) */
/* Caret editing of both keyboards (pad shortcuts and the USB keyboard, docs/TEXT_INPUT.md). Character keys, space, "Usuń znak"
 * and inserted text act at the caret; "Usuń znak" removes the character before it. A one-shot Shift (*_shift) swaps the case
 * of the next character key (letters, Polish letters too) and then turns off. */
enum { TEXT_MOVE_LEFT=1, TEXT_MOVE_RIGHT, TEXT_MOVE_HOME, TEXT_MOVE_END, TEXT_ERASE_BACK, TEXT_ERASE_FORWARD, TEXT_ERASE_ALL };
int search_editor_edit(SearchEditor *editor,unsigned op);  /* 0, -1 invalid op */
int text_editor_edit(TextEditor *editor,unsigned op);
/* One typed character (valid UTF-8, no control characters) at the caret: 0, 1 limit reached, -1 invalid. */
int search_editor_insert(SearchEditor *editor,const char *character);
int text_editor_insert(TextEditor *editor,const char *character);
void search_editor_shift(SearchEditor *editor);            /* toggles the one-shot Shift */
void text_editor_shift(TextEditor *editor);
/* Label of a key with its case swapped (a-z, ą ć ę ł ń ó ś ź ż and capitals); other labels unchanged. */
const char *text_case_swap(const char *label);
/* Caret of the draft, clamped to its length and moved back to a character boundary (drafts written directly). */
unsigned text_caret(const char *draft,unsigned cursor);
#endif
