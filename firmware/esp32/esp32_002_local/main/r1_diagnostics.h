#pragma once
#include "r1_link.h"
/* All APIs run on the WSS business owner; they never acquire physical authority. */
void r1_diag_note(const char *event); /* compile-time allowlisted labels only */
void r1_diag_disconnect(void);
bool r1_diag_tick(r1_link_t *,const char *boot);
bool r1_diag_handle(r1_link_t *,const r1_wire_t *,bool maintenance_safe,const char *boot);
