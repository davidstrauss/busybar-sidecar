/* Host stand-in for the network record. Not firmware code. */
#pragma once

#define RECORD_NETWORK "network"

typedef struct Network Network;

void network_init_current_thread(Network* instance);
void network_deinit_current_thread(Network* instance);
