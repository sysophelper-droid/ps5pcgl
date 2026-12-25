/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Per-game controls and invitation selection | Ustawienia gry i wybór zaproszeń */
#include "menu.h"
#include "game_id.h"
static const char *const modes[]={"online.offline","online.valve","online.ceg"};
static const char *const invites[]={"online.off","online.join_now","online.ask","online.show"};
SoRow so_menu_row(const SoMenu *m,unsigned row)
{
    if(!m||m->options.mode>SO_CEG||m->options.invites>SO_SHOW||!game_id_steam_appid(m->app))
        return (SoRow){0};
    SoOptions o=m->options;int normal=o.mode==SO_ONLINE;
    switch(row){
    case SO_MENU_MODE:return (SoRow){"online.mode",modes[o.mode],1};
    case SO_MENU_KEEP:return (SoRow){"online.login",o.keep?"online.keep":"online.once",o.mode!=SO_OFF};
    case SO_MENU_INVITES:return (SoRow){"online.invites",invites[o.invites],normal};
    case SO_MENU_VISIBLE:return (SoRow){"online.presence",o.invisible?"online.invisible":"online.visible",normal};
    case SO_MENU_NOTICE:return (SoRow){"online.notice",o.notice?"online.on":"online.off",normal};
    case SO_MENU_CHAIN:return (SoRow){"online.chain",o.chain?"online.on":"online.off",o.mode!=SO_OFF&&!o.keep};
    default:return (SoRow){0};
    }
}
int so_menu_change(SoMenu *m,unsigned row,int confirmed,const char **question)
{
    if(!question)return SO_FORMAT;
    *question=NULL;
    if(!so_menu_row(m,row).enabled)return SO_CONFLICT;
    SoOptions *o=&m->options;
    if(row==SO_MENU_MODE){
        if(!o->mode&&!confirmed){*question="online.warn_play";return 1;}
        o->mode=o->mode?SO_OFF:(m->ceg?SO_CEG:SO_ONLINE);
        o->keep=o->chain=0;o->invites=o->mode==SO_ONLINE?SO_ASK:SO_INVITES_OFF;
        m->social=(SoSocial){0};
    }else if(row==SO_MENU_KEEP){
        if(!o->keep&&!confirmed){*question="online.warn_keep";return 1;}
        o->keep=!o->keep;if(o->keep)o->chain=0;
    }else if(row==SO_MENU_INVITES){
        unsigned choice=(o->invites+1)%4;
        if(choice==SO_JOIN&&!confirmed){*question="online.warn_join";return 1;}
        o->invites=choice;
    }else if(row==SO_MENU_VISIBLE)o->invisible=!o->invisible;
    else if(row==SO_MENU_NOTICE)o->notice=!o->notice;
    else if(row==SO_MENU_CHAIN)o->chain=!o->chain;
    return SO_OK;
}
int so_menu_friend(SoMenu *m,uint64_t owner,const SoFriend *p,int join)
{
    if(!m||!p||!owner||owner!=m->owner||!p->id||p->id==owner||m->options.mode!=SO_ONLINE)return SO_AUTH;
    SoSocial *s=&m->social;
    if(join){
        if(p->app!=m->app||!p->lobby||!p->state)return SO_CONFLICT;
        s->join_friend=s->join_friend==p->id?0:p->id;return SO_OK;
    }
    if(s->count>SO_INVITES)return SO_LIMIT;
    for(unsigned i=0;i<s->count;++i)if(s->invites[i]==p->id){
        s->invites[i]=s->invites[--s->count];s->invites[s->count]=0;return SO_OK;
    }
    if(s->count==SO_INVITES)return SO_LIMIT;
    s->invites[s->count++]=p->id;return SO_OK;
}
const char *so_message(int result)
{
    switch(result){
    case SO_OK:return "online.ready";
    case SO_IO:return "online.storage_error";
    case SO_AUTH:return "online.account_error";
    case SO_LIMIT:return "online.limit_error";
    case SO_FORMAT:return "online.data_error";
    case SO_CONFLICT:return "online.conflict";
    case SO_VERIFY:return "online.verify_error";
    case SO_UNSUPPORTED:return "online.unsupported";
    case SO_FALLBACK:return "online.fallback";
    case SO_PACKAGE_GONE:return "online.package_gone";
    case SO_RUNTIME:return "online.runtime_error";
    case SO_CANCEL:return "online.cancelled";
    default:return "online.network_error";
    }
}
