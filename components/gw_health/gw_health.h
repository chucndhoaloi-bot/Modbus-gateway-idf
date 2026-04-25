#ifndef GW_HEALTH_H
#define GW_HEALTH_H

#include <stdint.h>

typedef struct {
    uint32_t free_heap;
    uint32_t min_heap;
    uint32_t uptime_s;
    uint16_t rtu_worker_stack_hwm;
    uint16_t tcp_accept_stack_hwm;
    uint16_t udp_server_stack_hwm;
    uint16_t console_stack_hwm;
} health_snapshot_t;

void health_monitor_task(void *param);
void health_get_snapshot(health_snapshot_t *snap);

#endif /* GW_HEALTH_H */
