#include "dm_stack.h"

#include <stdio.h>
#include <string.h>

enum { QUANTITY = 70, MAX_STACK = 99, ITEM_BYTES = 1024 };

uint64_t dm_diag_srv_item(uint32_t id);
int dm_item_write(uint8_t *base, uint64_t item, uint8_t *bits);
uint64_t dm_item_make(uint8_t *base, uint64_t game, uint64_t room,
                      const uint8_t *bits, int length, int *sockets);

static _Thread_local int dispatching;

int dm_stack_dispatching(void) { return dispatching; }

static uint32_t item_code(uint8_t *base, uint64_t item) {
    return ((uint32_t (*)(uint64_t))(base + 0x570260))(item) & 0xffffff;
}

static int is_potion(uint8_t *base, uint64_t item) {
    static const char codes[][4] = {
        "hp1", "hp2", "hp3", "hp4", "hp5", "mp1", "mp2", "mp3",
        "mp4", "mp5", "rvs", "rvl", "vps", "yps", "wms"
    };
    uint32_t code = item_code(base, item);
    for (unsigned i = 0; i < sizeof codes / sizeof codes[0]; ++i)
        if (!memcmp(&code, codes[i], 3)) return 1;
    return 0;
}

static int quantity(uint8_t *base, uint64_t item) {
    return ((int (*)(uint64_t, int, int))(base + 0x5b9290))(item, QUANTITY, 0);
}

static void set_quantity(uint8_t *base, uint64_t player, uint64_t item, int count) {
    uint32_t code = item_code(base, item);
    ((void (*)(uint64_t, int, int, int))(base + 0x5bc5a0))(
        item, QUANTITY, count - quantity(base, item), 0);
    uint64_t data = *(uint64_t *)(item + 0x10);
    *(uint32_t *)(data + 0x18) &= ~0x200000u;
    if (!memcmp(&code, "rvs", 3) || !memcmp(&code, "rvl", 3))
        *(uint8_t *)(data + 0x9c) = count > 1 ? count : 0;
    uint64_t player_data = *(uint64_t *)(player + 0x10);
    uint64_t client = player_data ? *(uint64_t *)(player_data + 0xf0) : 0;
    if (client)
        ((void (*)(uint64_t, uint64_t, int, int, int, int))(base + 0x63cc80))(
            client, item, 1, QUANTITY, count, 0);
}

static void destroy(uint8_t *base, uint64_t game, uint64_t item) {
    ((void (*)(uint64_t, uint64_t))(base + 0x658be0))(game, item);
}

static int restore_stack(uint8_t *base, uint64_t game, uint64_t player,
                         uint64_t item, uint64_t inv, uint32_t x, uint32_t y,
                         int count) {
    uint64_t data = *(uint64_t *)(item + 0x10);
    uint64_t pos = *(uint64_t *)(item + 0x38);
    *(uint8_t *)(data + 0x55) = 0;
    *(uint32_t *)(pos + 0x10) = x;
    *(uint32_t *)(pos + 0x14) = y;
    uint64_t placed = item, other = 0;
    ((int (*)(uint64_t, uint64_t, uint64_t *, uint64_t *))(base + 0x6f1940))(
        game, player, &placed, &other);
    if (*(uint64_t *)(data + 0xa0) != inv) return 0;
    ((void (*)(uint64_t, uint64_t, uint64_t, int, int, int, int, int, uint64_t))
        (base + 0x642f70))(game, player, item, 1, 2, 0, 0, 0, x | (uint64_t)y << 16);
    set_quantity(base, player, item, count);
    return 1;
}

dm_stack_result dm_stack_c2s(uint8_t *base, const uint64_t *regs,
                            const uint8_t *packet, uint32_t length) {
    if (!length || !regs[0] || !regs[1]) return DM_STACK_UNHANDLED;
    int belt = packet[0] == 0x53;
    if (belt ? length < 5 : packet[0] != 0x26 || length < 36)
        return DM_STACK_UNHANDLED;

    uint32_t id;
    memcpy(&id, packet + (belt ? 1 : 10), sizeof id);
    uint64_t item = dm_diag_srv_item(id);
    if (!item || !is_potion(base, item)) return DM_STACK_UNHANDLED;

    uint64_t game = regs[0], player = regs[1];
    uint64_t inv = *(uint64_t *)(player + 0x90);
    uint64_t data = *(uint64_t *)(item + 0x10);
    uint64_t pos = *(uint64_t *)(item + 0x38);
    if (!inv || !data || !pos || *(uint64_t *)(data + 0xa0) != inv)
        return DM_STACK_UNHANDLED;

    int count = quantity(base, item);
    if (count <= 1) return DM_STACK_UNHANDLED;
    if (count > MAX_STACK || *(uint32_t *)(item + 0xc) != 0 ||
        *(uint8_t *)(data + 0x55) != 0)
        return DM_STACK_REJECTED;

    // As in Plus, stock dispatch applies the potion effect or moves the original
    // item to the belt. The remaining quantity returns to its original cell.
    uint32_t x = *(uint32_t *)(pos + 0x10), y = *(uint32_t *)(pos + 0x14);
    uint64_t player_pos = *(uint64_t *)(player + 0x38);
    uint64_t room = player_pos ? *(uint64_t *)(player_pos + 0x20) : 0;
    uint8_t bits[ITEM_BYTES];
    int size = dm_item_write(base, item, bits);
    if (!size || !room) return DM_STACK_REJECTED;
    uint64_t remainder = dm_item_make(base, game, room, bits, size, NULL);
    if (!remainder) return DM_STACK_REJECTED;
    if (!*(uint64_t *)(remainder + 0x10) || !*(uint64_t *)(remainder + 0x38)) {
        destroy(base, game, remainder);
        return DM_STACK_REJECTED;
    }

    dispatching = 1;
    ((void (*)(uint64_t, uint64_t, const void *, uint32_t))(base + 0x6e5b40))(
        game, player, (const void *)(uintptr_t)regs[2], length);
    dispatching = 0;
    uint64_t after = dm_diag_srv_item(id);
    if (belt ? !after || *(uint32_t *)(after + 0xc) != 2
             : after && *(uint64_t *)(after + 0x10)) {
        destroy(base, game, remainder);
        return DM_STACK_HANDLED;
    }
    if (belt) set_quantity(base, player, after, 1);
    if (!restore_stack(base, game, player, remainder, inv, x, y, count - 1)) {
        fprintf(stderr, "potion stack: restore failed for item %u at %u,%u\n", id, x, y);
        destroy(base, game, remainder);
    }
    return DM_STACK_HANDLED;
}
