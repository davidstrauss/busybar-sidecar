/* Host stand-in for the firmware DNS glue. Not firmware code. */
#pragma once

#include <mongoose.h>

void mongoose_dns_init(struct mg_mgr* mgr);
void mongoose_dns_deinit(struct mg_mgr* mgr);
