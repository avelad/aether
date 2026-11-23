#pragma once
#include <stdbool.h>
typedef struct {
    bool connected;
} net_status_t;
void svc_net_get(net_status_t *out);
