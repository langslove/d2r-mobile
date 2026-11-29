#ifndef DM_STACK_H
#define DM_STACK_H

#include <stdint.h>

typedef enum {
    DM_STACK_UNHANDLED,
    DM_STACK_HANDLED,
    DM_STACK_REJECTED
} dm_stack_result;

int dm_stack_dispatching(void);
void dm_stack_compact_tick(uint8_t *base, uint64_t game, uint64_t player);
void dm_stack_srv_tick(uint8_t *base, uint64_t game, uint64_t player);
dm_stack_result dm_stack_c2s(uint8_t *base, const uint64_t *regs,
                            const uint8_t *packet, uint32_t length);

#endif
