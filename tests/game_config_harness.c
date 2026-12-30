/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): Host tests for game configuration files | Testy plików konfiguracyjnych gry na hoście */
#include "game_config.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
static GameConfig *g;
static char game[1024],prefix[1024],store[1024];
static int run(unsigned cmd,unsigned row,const char *text){
    GameConfigJob j={.appid=501,.command=cmd,.row=row};
    if(text)strcpy(j.text,text);
    return game_config_run(g,&j,game,prefix,store);
}
static unsigned find(const char *file){
    for(unsigned i=0;i<g->count;++i)if(!strcmp(g->files[i].path,file))return i;
    return GAME_CONFIG_FILES;
}
static void write_file(const char *path,const void *p,size_t n){
    FILE *f=fopen(path,"wb");assert(f&&fwrite(p,1,n,f)==n&&!fclose(f));
}
static void check_file(const char *path,const void *p,size_t n){
    unsigned char buf[1024];assert(n<=sizeof(buf));
    FILE *f=fopen(path,"rb");assert(f&&fread(buf,1,n,f)==n&&!memcmp(buf,p,n)&&fgetc(f)==EOF&&!fclose(f));
}
#define WRITE(path,s) write_file(path,s,sizeof(s)-1)
#define CHECK(path,s) check_file(path,s,sizeof(s)-1)
static void make(const char *path){assert(!mkdir(path,0700));}
static void scan(void){assert(run(CONFIG_SCAN,0,NULL)==CONFIG_OK);}
static int select_file(const char *file){
    scan();unsigned row=find(file);assert(row<g->count);return run(CONFIG_OPEN,row,NULL);
}
static void roots(void){
    make("game/steam_SETTINGS");make("game/.ps5steam-x");make("game/Goldberg SteamEmu Saves");make("game/sub");
    WRITE("game/steam_SETTINGS/secret.cfg","no");WRITE("game/.ps5steam-x/options.ini","no");
    WRITE("game/Goldberg SteamEmu Saves/private.txt","no");WRITE("game/steam_appid.txt","no");WRITE("game/Steam_Emu.ini","no");
    WRITE("game/ps5steam-layer.txt","no");WRITE("game/a.reg","no");WRITE("game/configs.main.ini","no");
    WRITE("game/Readme.TXT","read");WRITE("game/sub/UserSettings.CfG","one");WRITE("outside.ini","unsafe");
    assert(!symlink("../outside.ini","game/symlink.ini")&&!symlink("..","game/escape"));
    assert(!link("outside.ini","game/hard.cfg")&&!mkfifo("game/pipe.ini",0600));
    make("prefix/drive_c");make("prefix/drive_c/users");make("prefix/drive_c/users/prospero");
    make("prefix/drive_c/users/prospero/Documents");make("prefix/drive_c/users/prospero/Saved Games");
    make("prefix/drive_c/users/prospero/AppData");make("prefix/drive_c/users/prospero/AppData/Local");
    make("prefix/drive_c/users/prospero/AppData/GSE Saves");
    WRITE("prefix/drive_c/users/prospero/AppData/GSE Saves/account_name.txt","no");
    WRITE("prefix/sys.ini","no");WRITE("prefix/drive_c/users/prospero/other.ini","no");
    WRITE("prefix/drive_c/users/prospero/Documents/a.conf","1");
    WRITE("prefix/drive_c/users/prospero/Saved Games/a.txt","2");
    WRITE("prefix/drive_c/users/prospero/AppData/Local/settings.ini","3");
    scan();assert(g->count==5&&!g->partial&&!strcmp(g->files[0].path,"prospero/AppData/Local/settings.ini"));
    assert(find("sub/UserSettings.CfG")==1&&find("Readme.TXT")==4);
    assert(!run(CONFIG_OPEN,0,NULL)&&run(CONFIG_EDIT,0,"4")==CONFIG_SAVED);
    CHECK("prefix/drive_c/users/prospero/AppData/Local/settings.ini","4");
    assert(!run(CONFIG_OPEN,1,NULL));assert(!rename("game/sub","old")&&!symlink("../old","game/sub"));
    assert(run(CONFIG_EDIT,0,"no")==CONFIG_CHANGED);CHECK("old/UserSettings.CfG","one");
    strcpy(g->files[1].path,"../outside.ini");assert(run(CONFIG_OPEN,1,NULL)==CONFIG_CHANGED);
    strcpy(g->files[1].path,"/outside.ini");assert(run(CONFIG_OPEN,1,NULL)==CONFIG_CHANGED);
    strcpy(g->files[0].path,"prospero/other.ini");assert(run(CONFIG_OPEN,0,NULL)==CONFIG_CHANGED);
    CHECK("outside.ini","unsafe");
}
static void edits(void){
    const char *path="game/Mixed.ini";
    WRITE(path,"\xef\xbb\xbf[Video]\r\n\tWidth = 1280  \n\r\nŁódź");
    assert(!select_file("Mixed.ini")&&g->doc.count==4&&!strcmp(game_config_line(&g->doc,1),"\tWidth = 1280  "));
    assert(run(CONFIG_EDIT,1,"Width=800")==CONFIG_SAVED);
    CHECK(path,"\xef\xbb\xbf[Video]\r\nWidth=800\n\r\nŁódź");
    assert(run(CONFIG_ADD,1,"Height=600")==CONFIG_SAVED);
    CHECK(path,"\xef\xbb\xbf[Video]\r\nWidth=800\nHeight=600\n\r\nŁódź");
    /* The penultimate line is blank. Removing only the last would introduce a final newline. */
    assert(run(CONFIG_DELETE,4,NULL)==CONFIG_ENDING);
    CHECK(path,"\xef\xbb\xbf[Video]\r\nWidth=800\nHeight=600\n\r\nŁódź");
    assert(run(CONFIG_DELETE,2,NULL)==CONFIG_SAVED);
    CHECK(path,"\xef\xbb\xbf[Video]\r\nWidth=800\n\r\nŁódź");
    assert(!select_file("Mixed.ini")&&g->previous&&g->original);
    assert(run(CONFIG_RESTORE,0,NULL)==CONFIG_RESTORED);
    CHECK(path,"\xef\xbb\xbf[Video]\r\nWidth=800\nHeight=600\n\r\nŁódź");
    assert(run(CONFIG_ORIGINAL,0,NULL)==CONFIG_RESTORED);
    assert(run(CONFIG_ORIGINAL,0,NULL)==CONFIG_RESTORED); /* a no-op must keep the previous version */
    CHECK(path,"\xef\xbb\xbf[Video]\r\n\tWidth = 1280  \n\r\nŁódź");
    assert(run(CONFIG_RESTORE,0,NULL)==CONFIG_RESTORED);
    CHECK(path,"\xef\xbb\xbf[Video]\r\nWidth=800\nHeight=600\n\r\nŁódź");
    WRITE("game/a.ini","a\nb");assert(!select_file("a.ini"));
    assert(run(CONFIG_ADD,1,"")==CONFIG_ENDING&&run(CONFIG_EDIT,1,"")==CONFIG_ENDING);CHECK("game/a.ini","a\nb");
    assert(run(CONFIG_ADD,1,"c")==CONFIG_SAVED);CHECK("game/a.ini","a\nb\nc");
    assert(run(CONFIG_DELETE,2,NULL)==CONFIG_SAVED);CHECK("game/a.ini","a\nb");
    assert(run(CONFIG_DELETE,0,NULL)==CONFIG_SAVED);CHECK("game/a.ini","b");
    assert(run(CONFIG_DELETE,0,NULL)==CONFIG_SAVED&&!g->doc.count);CHECK("game/a.ini","");
    assert(run(CONFIG_ADD,0,"a")==CONFIG_SAVED);CHECK("game/a.ini","a");
    assert(run(CONFIG_ADD,0,"b")==CONFIG_SAVED);CHECK("game/a.ini","a\r\nb");
    WRITE("game/ctrl.txt","1\r2\r");assert(!select_file("ctrl.txt"));
    assert(run(CONFIG_ADD,1,"3")==CONFIG_SAVED);CHECK("game/ctrl.txt","1\r2\r3\r");
    assert(run(CONFIG_DELETE,2,NULL)==CONFIG_SAVED);CHECK("game/ctrl.txt","1\r2\r");
}
static void encodings(void){
    WRITE("game/w.ini","\xff\xfe" "a\0\r\0\n\0=\xd8\x00\xde\n\0");
    assert(!select_file("w.ini")&&g->doc.count==2&&!strcmp(game_config_line(&g->doc,1),"😀"));
    assert(run(CONFIG_EDIT,0,"ą😀")==CONFIG_SAVED);
    CHECK("game/w.ini","\xff\xfe\x05\x01=\xd8\x00\xde\r\0\n\0=\xd8\x00\xde\n\0");
    assert(run(CONFIG_ADD,1,"b")==CONFIG_SAVED);
    CHECK("game/w.ini","\xff\xfe\x05\x01=\xd8\x00\xde\r\0\n\0=\xd8\x00\xde\n\0b\0\n\0");
    WRITE("game/no.ini","a\0=\0" "1\0\n\0");assert(!select_file("no.ini"));
    assert(run(CONFIG_EDIT,0,"b=2")==CONFIG_SAVED);CHECK("game/no.ini","b\0=\0" "2\0\n\0");
    WRITE("game/old.cfg",";\x8a\xff\r\nx=1 ;\xe9\r\n");assert(!select_file("old.cfg")&&g->doc.encoding==CONFIG_BYTES);
    assert(run(CONFIG_EDIT,1,"x=2 ;é")==CONFIG_SAVED);CHECK("game/old.cfg",";\x8a\xff\r\nx=2 ;\xe9\r\n");
    assert(run(CONFIG_EDIT,1,"x=2 ;ó")==CONFIG_LEGACY&&run(CONFIG_ADD,1,"ł")==CONFIG_LEGACY);
    assert(run(CONFIG_EDIT,1,"x=2\n3")==CONFIG_UNSUPPORTED);
    WRITE("game/utf.txt","Zażółć\n😄\n");assert(!select_file("utf.txt")&&g->doc.encoding==CONFIG_UTF8);
    assert(run(CONFIG_EDIT,1,"Ś")==CONFIG_SAVED);CHECK("game/utf.txt","Zażółć\nŚ\n");
}
static void refusal(void){
    WRITE("game/bad.ini","\xff\xfe" "x\0\r");assert(select_file("bad.ini")==CONFIG_UNSUPPORTED);
    WRITE("game/bad.ini","\xff\xfe\0\xd8");assert(select_file("bad.ini")==CONFIG_UNSUPPORTED);
    WRITE("game/bad.ini","\xfe\xff\0x");assert(select_file("bad.ini")==CONFIG_UNSUPPORTED);
    WRITE("game/bad.ini","\xef\xbb\xbf\xc0\x80");assert(select_file("bad.ini")==CONFIG_UNSUPPORTED);
    WRITE("game/bad.ini","PNG\x01");assert(select_file("bad.ini")==CONFIG_UNSUPPORTED);
    WRITE("game/bad.ini","x\0y");assert(select_file("bad.ini")==CONFIG_UNSUPPORTED);
    char *big=memory_alloc(GAME_CONFIG_BYTES+1);assert(big);memset(big,'x',GAME_CONFIG_BYTES+1);
    write_file("game/big.txt",big,GAME_CONFIG_BYTES+1);assert(select_file("big.txt")==CONFIG_LIMIT);
    write_file("game/big.txt",big,GAME_CONFIG_BYTES);assert(!select_file("big.txt"));
    assert(run(CONFIG_ADD,0,"x")==CONFIG_LIMIT);memset(big,'\n',GAME_CONFIG_LINES+1);
    write_file("game/big.txt",big,GAME_CONFIG_LINES+1);assert(select_file("big.txt")==CONFIG_LIMIT);memory_free(big);
    WRITE("game/check.ini","a=1");assert(!chmod("game/check.ini",0444));
    assert(select_file("check.ini")==CONFIG_READONLY&&run(CONFIG_EDIT,0,"x")==CONFIG_READONLY);
    assert(!chmod("game/check.ini",0644)&&!select_file("check.ini"));
    struct timespec times[2]={g->stamp.mtime,g->stamp.mtime};
    WRITE("game/check.ini","b=1");assert(!utimensat(AT_FDCWD,"game/check.ini",times,0));
    assert(run(CONFIG_EDIT,0,"a=2")==CONFIG_CHANGED);CHECK("game/check.ini","b=1");
    assert(!select_file("check.ini"));assert(!rename("game/check.ini","away")&&!symlink("../away","game/check.ini"));
    assert(run(CONFIG_EDIT,0,"b=2")==CONFIG_CHANGED);CHECK("away","b=1");
    WRITE("game/stale.ini","old");assert(!select_file("stale.ini")&&run(CONFIG_EDIT,0,"new")==CONFIG_SAVED);
    WRITE("game/stale.ini","mod");assert(run(CONFIG_RESTORE,0,NULL)==CONFIG_CHANGED);CHECK("game/stale.ini","mod");
    /* Backups are hostile input too. Refuse a damaged or swapped file, including on an ordinary edit. */
    DIR *dir=opendir("store/config-backups");assert(dir);struct dirent *entry;
    while((entry=readdir(dir)))if(strstr(entry->d_name,".previous")){
        char path[512];snprintf(path,sizeof(path),"store/config-backups/%s",entry->d_name);WRITE(path,"damaged");
    }
    closedir(dir);
    assert(!select_file("stale.ini")&&run(CONFIG_RESTORE,0,NULL)==CONFIG_BACKUP);
    assert(run(CONFIG_EDIT,0,"new")==CONFIG_BACKUP);CHECK("game/stale.ini","mod");
    make("game/one");make("game/one/2");make("game/one/2/3");make("game/one/2/3/4");make("game/one/2/3/4/5");
    make("game/one/2/3/4/5/6");make("game/one/2/3/4/5/6/7");make("game/one/2/3/4/5/6/7/8");make("game/one/2/3/4/5/6/7/8/9");
    WRITE("game/one/2/3/4/5/6/7/8/a.ini","8");WRITE("game/one/2/3/4/5/6/7/8/9/a.ini","9");
    scan();assert(g->partial&&find("one/2/3/4/5/6/7/8/a.ini")<g->count&&find("one/2/3/4/5/6/7/8/9/a.ini")==GAME_CONFIG_FILES);
    WRITE("game/nocopy.ini","old");assert(!select_file("nocopy.ini"));
    assert(!rename("store/config-backups","copies")&&!symlink("../copies","store/config-backups"));
    assert(run(CONFIG_EDIT,0,"new")==CONFIG_BACKUP);CHECK("game/nocopy.ini","old");
    for(unsigned i=0;i<150;++i){char p[64];snprintf(p,sizeof(p),"game/file%u.txt",i);WRITE(p,"hi");}
    scan();assert(g->count==GAME_CONFIG_FILES&&g->partial&&find("Mixed.ini")<g->count);
}
int main(int argc,char **argv){
    assert(argc==2&&!chdir(argv[1]));make("game");make("prefix");make("store");
    snprintf(game,sizeof(game),"%s/game",argv[1]);snprintf(prefix,sizeof(prefix),"%s/prefix",argv[1]);
    snprintf(store,sizeof(store),"%s/store",argv[1]);g=memory_calloc(1,sizeof(*g));assert(g);
    roots();edits();encodings();refusal();
    memory_free(g);MemoryStats stats;memory_stats(&stats);assert(!stats.current&&stats.peak<1024*1024);return 0;
}
