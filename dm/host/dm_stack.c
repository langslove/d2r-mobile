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

static void collect_bag_stacks(uint8_t *base, uint64_t game, uint64_t player);

void dm_stack_srv_tick(uint8_t *base, uint64_t game, uint64_t player) {
    if (*(uint32_t *)(game + 0x170) % 25 == 0)
        collect_bag_stacks(base, game, player);
    // A legacy compact record carries no quantity. Only live, placed items
    // with that record flag qualify. set_quantity clears it after conversion.
    if ((*(uint32_t *)(game + 0x170) & 7) != 0) return;
    const uint64_t *items = (const uint64_t *)(game + 0x2e30);
    for (unsigned bucket = 0; bucket < 128; ++bucket) {
        uint64_t item = items[bucket];
        for (unsigned n = 0; item && n < 4096; ++n, item = *(uint64_t *)(item + 0x158)) {
            if (*(uint32_t *)item != 4) continue;
            uint32_t mode = *(uint32_t *)(item + 0xc);
            if (mode != 0 && mode != 2) continue;
            uint64_t data = *(uint64_t *)(item + 0x10);
            if (!data || !(*(uint32_t *)(data + 0x18) & 0x200000u) ||
                !*(uint64_t *)(data + 0xa0)) continue;
            if (is_potion(base, item) && quantity(base, item) == 0)
                set_quantity(base, player, item, 1);
        }
    }
}

static void destroy(uint8_t *base, uint64_t game, uint64_t item) {
    ((void (*)(uint64_t, uint64_t))(base + 0x658be0))(game, item);
}

static int restore_stack(uint8_t *base, uint64_t game, uint64_t player,
                         uint64_t item, uint64_t inv, uint32_t x, uint32_t y,
                         int count) {
    uint64_t data = *(uint64_t *)(item + 0x10);
    uint64_t pos = *(uint64_t *)(item + 0x38);
    ((void (*)(uint64_t, int))(base + 0x5ca8a0))(item, 0);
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

// Plus free_cell reads the live inventory grid, including expanded layouts.
static int free_bag_cell(uint64_t inv, uint32_t *x, uint32_t *y) {
    uint64_t grids = *(uint64_t *)(inv + 0x20);
    if (!grids || *(uint64_t *)(inv + 0x28) <= 2) return 0;
    uint64_t grid = grids + 0x40;
    const uint64_t *cells = *(const uint64_t **)(grid + 0x18);
    unsigned width = *(uint8_t *)(grid + 0x10);
    unsigned height = *(uint8_t *)(grid + 0x11);
    if (!cells || !width) return 0;
    for (unsigned cell = 0; cell < width * height; ++cell) {
        if (cells[cell]) continue;
        *x = cell % width;
        *y = cell / width;
        return 1;
    }
    return 0;
}

static void remove_staged(uint8_t *base, uint64_t game, uint64_t player,
                          uint64_t item, uint32_t x, uint32_t y) {
    ((void (*)(uint64_t))(base + 0x55e430))(item);
    ((void (*)(uint64_t, uint64_t, uint64_t, int, int, int, int, int, uint64_t))
        (base + 0x642f70))(game, player, item, 0x20, 4, 0, 0, y, x);
    destroy(base, game, item);
}

typedef struct {
    uint64_t item;
    uint32_t id, code;
    unsigned count, x, y;
} bag_potion;

void dm_stack_compact_tick(uint8_t *base, uint64_t game, uint64_t player) {
    // Scan on the server cadence, outside a cursor transaction. A settled bag
    // causes no writes or client notifications on subsequent ticks.
    if ((*(uint32_t *)(game + 0x170) & 7) != 0 || dispatching) return;
    uint64_t inv = *(uint64_t *)(player + 0x90);
    if (!inv || *(uint64_t *)(inv + 0x40)) return;
    uint64_t grids = *(uint64_t *)(inv + 0x20);
    if (!grids || *(uint64_t *)(inv + 0x28) <= 2) return;
    uint64_t grid = grids + 0x40;
    const uint64_t *cells = *(const uint64_t **)(grid + 0x18);
    unsigned width = *(uint8_t *)(grid + 0x10);
    unsigned height = *(uint8_t *)(grid + 0x11);
    bag_potion potions[128];
    unsigned used = 0;
    if (!cells || !width || width * height > sizeof potions / sizeof potions[0]) return;
    for (unsigned cell = 0; cell < width * height; ++cell) {
        uint64_t item = cells[cell];
        if (!item || *(uint32_t *)item != 4 || *(uint32_t *)(item + 0xc) != 0) continue;
        uint64_t data = *(uint64_t *)(item + 0x10);
        uint64_t pos = *(uint64_t *)(item + 0x38);
        unsigned x = cell % width, y = cell / width;
        if (!data || !pos || *(uint64_t *)(data + 0xa0) != inv ||
            *(uint8_t *)(data + 0x55) != 0 || *(uint32_t *)(pos + 0x10) != x ||
            *(uint32_t *)(pos + 0x14) != y || !is_potion(base, item)) continue;
        int count = quantity(base, item);
        if (count < 1 || count > MAX_STACK) continue;
        potions[used++] = (bag_potion){
            item, *(uint32_t *)(item + 8), item_code(base, item), count, x, y
        };
    }

    for (unsigned i = 0; i < used; ++i) {
        bag_potion *target = &potions[i];
        if (!target->count) continue;
        unsigned before = target->count;
        for (unsigned j = i + 1; j < used && target->count < MAX_STACK; ++j) {
            bag_potion *source = &potions[j];
            if (source->code != target->code || !source->count) continue;
            unsigned room = MAX_STACK - target->count;
            unsigned moved = source->count < room ? source->count : room;
            source->count -= moved;
            target->count += moved;
            if (source->count)
                set_quantity(base, player, source->item, source->count);
            else
                remove_staged(base, game, player, source->item, source->x, source->y);
        }
        if (target->count != before) {
            set_quantity(base, player, target->item, target->count);
            fprintf(stderr, "potion stack: compact id=%u %u->%u\n",
                    target->id, before, target->count);
        }
    }
}

static void collect_bag_stacks(uint8_t *base, uint64_t game, uint64_t player) {
    uint64_t inv = *(uint64_t *)(player + 0x90);
    if (!inv || *(uint64_t *)(inv + 0x40)) return;
    uint64_t grids = *(uint64_t *)(inv + 0x20);
    if (!grids || *(uint64_t *)(inv + 0x28) <= 2) return;
    uint64_t grid = grids + 0x40;
    const uint64_t *cells = *(const uint64_t **)(grid + 0x18);
    unsigned width = *(uint8_t *)(grid + 0x10);
    unsigned height = *(uint8_t *)(grid + 0x11);
    if (!cells || !width || width * height > 256) return;

    struct { uint32_t code; uint64_t item; int count; } open[15];
    unsigned kinds = 0;
    for (unsigned i = 0; i < width * height; ++i) {
        uint64_t item = cells[i];
        if (!item || *(uint32_t *)(item + 0xc) != 0) continue;
        uint64_t data = *(uint64_t *)(item + 0x10);
        uint64_t pos = *(uint64_t *)(item + 0x38);
        if (!data || !pos || *(uint64_t *)(data + 0xa0) != inv ||
            *(uint8_t *)(data + 0x55) != 0 ||
            *(uint32_t *)(pos + 0x10) != i % width ||
            *(uint32_t *)(pos + 0x14) != i / width || !is_potion(base, item))
            continue;
        int count = quantity(base, item);
        if (count < 1 || count > MAX_STACK) continue;
        uint32_t code = item_code(base, item);
        unsigned k = 0;
        while (k < kinds && open[k].code != code) ++k;
        if (k == kinds) {
            if (kinds == sizeof open / sizeof open[0]) continue;
            ++kinds;
            open[k].code = code;
            open[k].item = 0;
        }
        if (open[k].item) {
            int move = MAX_STACK - open[k].count;
            if (move > count) move = count;
            open[k].count += move;
            set_quantity(base, player, open[k].item, open[k].count);
            count -= move;
            if (open[k].count == MAX_STACK) open[k].item = 0;
            if (!count) {
                remove_staged(base, game, player, item, i % width, i / width);
                continue;
            }
            set_quantity(base, player, item, count);
        }
        if (count < MAX_STACK) {
            open[k].item = item;
            open[k].count = count;
        }
    }
}

static void dispatch_stock(uint8_t *base, uint64_t game, uint64_t player,
                           const uint8_t *packet, uint32_t length) {
    dispatching = 1;
    ((void (*)(uint64_t, uint64_t, const void *, uint32_t))(base + 0x6e5b40))(
        game, player, packet, length);
    dispatching = 0;
}

dm_stack_result dm_stack_c2s(uint8_t *base, const uint64_t *regs,
                            const uint8_t *packet, uint32_t length) {
    if (!length || !regs[0] || !regs[1]) return DM_STACK_UNHANDLED;
    int exchange = packet[0] == 0x25;
    int manual = packet[0] == 0x23 || exchange;
    int belt = packet[0] == 0x53;
    if (manual ? length != (exchange ? 13u : 9u) : belt ? length < 5 : packet[0] != 0x26 || length < 36)
        return DM_STACK_UNHANDLED;

    uint32_t id;
    memcpy(&id, packet + (belt || manual ? 1 : 10), sizeof id);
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
    if (count > MAX_STACK) return DM_STACK_REJECTED;
    if (manual) {
        if (*(uint64_t *)(inv + 0x40) != item || *(uint32_t *)(item + 0xc) != 4)
            return DM_STACK_REJECTED;
        uint32_t slot;
        memcpy(&slot, packet + (exchange ? 9 : 5), sizeof slot);
        uint64_t grids = *(uint64_t *)(inv + 0x20);
        if (!grids || *(uint64_t *)(inv + 0x28) < 2 || slot >= 16)
            return DM_STACK_REJECTED;
        uint64_t cells = *(uint64_t *)(grids + 0x20 + 0x18);
        unsigned capacity = *(uint8_t *)(grids + 0x20 + 0x10) *
                            *(uint8_t *)(grids + 0x20 + 0x11);
        if (!cells || slot >= capacity) return DM_STACK_REJECTED;
        uint64_t occupant = ((const uint64_t *)cells)[slot];
        if (exchange) {
            // Stock 0x25 identifies both items and the occupied belt slot.
            uint32_t target_id;
            memcpy(&target_id, packet + 5, sizeof target_id);
            if (!occupant || *(uint32_t *)(occupant + 8) != target_id ||
                *(uint32_t *)(occupant + 0xc) != 2 ||
                !is_potion(base, occupant) || quantity(base, occupant) != 1)
                return DM_STACK_REJECTED;
        } else if (occupant) {
            return DM_STACK_REJECTED;
        }
    } else if (*(uint32_t *)(item + 0xc) != 0 || *(uint8_t *)(data + 0x55) != 0) {
        return DM_STACK_REJECTED;
    }

    // Reserve the remainder before stock dispatch. The original request keeps
    // its original item identity and goes through stock validation and effects.
    uint32_t x = 0, y = 0;
    uint64_t player_pos = *(uint64_t *)(player + 0x38);
    uint64_t room = player_pos ? *(uint64_t *)(player_pos + 0x20) : 0;
    uint8_t bits[ITEM_BYTES];
    int size = dm_item_write(base, item, bits);
    if (!size || !room || !free_bag_cell(inv, &x, &y))
        return DM_STACK_REJECTED;

    uint64_t bottle = dm_item_make(base, game, room, bits, size, NULL);
    if (!bottle) return DM_STACK_REJECTED;
    uint64_t bottle_data = *(uint64_t *)(bottle + 0x10);
    uint64_t bottle_pos = *(uint64_t *)(bottle + 0x38);
    if (!bottle_data || !bottle_pos ||
        !restore_stack(base, game, player, bottle, inv, x, y, count - 1)) {
        destroy(base, game, bottle);
        fprintf(stderr, "potion stack: stage rejected op=%02x len=%u id=%u x=%u y=%u\n", packet[0], length, id, x, y);
        return DM_STACK_REJECTED;
    }

    fprintf(stderr, "potion stack: staged op=%02x len=%u id=%u copy=%u qty=%d mode=%u page=%u\n",
            packet[0], length, id, *(uint32_t *)(bottle + 8), quantity(base, bottle),
            *(uint32_t *)(bottle + 0xc), *(uint8_t *)(bottle_data + 0x55));
    set_quantity(base, player, item, 1);
    dispatch_stock(base, game, player, packet, length);
    uint64_t after = dm_diag_srv_item(id);
    uint64_t after_data = after ? *(uint64_t *)(after + 0x10) : 0;
    int mode = after_data ? (int)*(uint32_t *)(after + 0xc) : -1;
    fprintf(stderr, "potion stack: stock op=%02x id=%u mode=%d remainder=%d\n",
            packet[0], id, mode, quantity(base, bottle));
    if (manual || belt ? mode == 2 : mode == -1)
        return DM_STACK_HANDLED;

    if (after_data) {
        set_quantity(base, player, after, count);
        remove_staged(base, game, player, bottle, x, y);
    } else {
        set_quantity(base, player, bottle, count);
    }
    return DM_STACK_REJECTED;
}
