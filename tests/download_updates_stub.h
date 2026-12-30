/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Download update hooks for the account-only stack harnesses, where download jobs are disabled. */
int download_check_updates(DownloadManager *d,uint32_t id){(void)d;(void)id;return dm_refuse();}
int download_updates_cancel(DownloadManager *d){(void)d;return dm_refuse();}
int download_updates_select(DownloadManager *d,uint32_t id){(void)d;(void)id;return dm_refuse();}
int download_updates_enqueue(DownloadManager *d,int all){(void)d;(void)all;return dm_refuse();}
void download_updates_status(DownloadManager *d,GameUpdates *out){(void)d;memset(out,0,sizeof(*out));}
void download_cdn_status(DownloadManager *d,unsigned provider,CdnView *out){(void)d;(void)provider;memset(out,0,sizeof(*out));}
int download_cdn_select(DownloadManager *d,unsigned provider,unsigned row){(void)d;(void)provider;(void)row;return dm_refuse();}
int download_cdn_test(DownloadManager *d,unsigned provider){(void)d;(void)provider;return dm_refuse();}
int download_query_branches(DownloadManager *d,uint32_t id){(void)d;(void)id;return dm_refuse();}
int download_preview_branch(DownloadManager *d,uint32_t id,unsigned row){(void)d;(void)id;(void)row;return dm_refuse();}
int download_set_branch(DownloadManager *d,uint32_t id,uint32_t token){(void)d;(void)id;(void)token;return dm_refuse();}
void download_branch_status(DownloadManager *d,SteamBranchView *v){(void)d;memset(v,0,sizeof(*v));}
