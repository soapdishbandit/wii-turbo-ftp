#ifndef CLIENT_EDITOR_H
#define CLIENT_EDITOR_H
#include "client_allowlist.h"
bool client_config_path(char *out,size_t size,const char *boot);
bool client_configure(client_allowlist *list,bool valid,const char *path);
bool client_save_single(const char *path,const client_allowlist *list);
#endif
