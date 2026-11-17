#include "memory.h"

#define MEMORY_ARENA_SIZE 0x00010000u
#define MEMORY_PARAGRAPH_SIZE 16u
#define MEMORY_MCB_FREE 0

typedef struct __attribute__((packed)) {
    u8 type;
    u16 owner;
    u16 paragraphs;
    u8 reserved[3];
    char name[8];
} memory_mcb;

typedef __UINTPTR_TYPE__ memory_address;

_Static_assert(sizeof(memory_mcb) == MEMORY_PARAGRAPH_SIZE,
    "DOS memory control blocks must be one paragraph");

static u8 memory_arena[MEMORY_ARENA_SIZE] __attribute__((aligned(16)));
static u16 next_owner = 1;

static memory_address arena_start(void)
{
    return (memory_address)memory_arena;
}

static memory_address arena_end(void)
{
    return arena_start() + MEMORY_ARENA_SIZE;
}

static memory_mcb *next_block(memory_mcb *block)
{
    return (memory_mcb *)((memory_address)block + sizeof(memory_mcb) +
        (u32)block->paragraphs * MEMORY_PARAGRAPH_SIZE);
}

static int chain_is_valid(void)
{
    memory_mcb *block = (memory_mcb *)memory_arena;
    memory_address end = arena_end();
    u32 visited = 0;

    while ((memory_address)block < end && visited++ < MEMORY_ARENA_SIZE /
            MEMORY_PARAGRAPH_SIZE) {
        memory_address next;

        if (block->type != 'M' && block->type != 'Z') {
            return 0;
        }
        next = (memory_address)next_block(block);
        if (next <= (memory_address)block || next > end ||
            (next & (MEMORY_PARAGRAPH_SIZE - 1)) != 0) {
            return 0;
        }
        if (block->type == 'Z') {
            return next == end;
        }
        if (next == end) {
            return 0;
        }
        block = (memory_mcb *)next;
    }
    return 0;
}

static void coalesce_free_blocks(void)
{
    memory_mcb *block = (memory_mcb *)memory_arena;
    memory_address end = arena_end();

    while ((memory_address)block < end) {
        memory_mcb *next = next_block(block);

        if (block->owner == MEMORY_MCB_FREE && (memory_address)next < end &&
            next->owner == MEMORY_MCB_FREE) {
            block->paragraphs = (u16)(block->paragraphs +
                next->paragraphs + 1);
            block->type = next->type;
        } else {
            block = next;
        }
    }
}

static int owner_is_in_use(u16 owner)
{
    memory_mcb *block = (memory_mcb *)memory_arena;
    memory_address end = arena_end();

    if (!chain_is_valid()) {
        return 1;
    }
    while ((memory_address)block < end) {
        if (block->owner == owner) {
            return 1;
        }
        block = next_block(block);
    }
    return 0;
}

void memory_initialize(void)
{
    memory_mcb *first = (memory_mcb *)memory_arena;
    u32 index;

    for (index = 0; index < MEMORY_ARENA_SIZE; ++index) {
        memory_arena[index] = 0;
    }
    first->type = 'Z';
    first->paragraphs = (u16)(MEMORY_ARENA_SIZE / MEMORY_PARAGRAPH_SIZE - 1);
    next_owner = 1;
}

u16 memory_create_owner(void)
{
    u32 attempts;

    for (attempts = 0; attempts < 0xFFFFu; ++attempts) {
        u16 candidate = next_owner++;

        if (next_owner == 0) {
            next_owner = 1;
        }
        if (candidate != 0 && !owner_is_in_use(candidate)) {
            return candidate;
        }
    }
    return 0;
}

void *memory_allocate(u32 bytes, u16 owner)
{
    memory_mcb *block = (memory_mcb *)memory_arena;
    memory_address end = arena_end();
    u32 requested;

    if (owner == 0 || bytes == 0 || bytes > 0xFFFFFFF0u ||
        !chain_is_valid()) {
        return 0;
    }
    requested = (bytes + MEMORY_PARAGRAPH_SIZE - 1) /
        MEMORY_PARAGRAPH_SIZE;

    while ((memory_address)block < end) {
        if (block->owner == MEMORY_MCB_FREE &&
            block->paragraphs >= requested) {
            u8 old_type = block->type;

            if ((u32)block->paragraphs > requested + 1) {
                memory_mcb *remaining = (memory_mcb *)((u8 *)block +
                    sizeof(memory_mcb) + requested * MEMORY_PARAGRAPH_SIZE);
                remaining->type = old_type;
                remaining->owner = MEMORY_MCB_FREE;
                remaining->paragraphs = (u16)(block->paragraphs -
                    requested - 1);
                block->type = 'M';
                block->paragraphs = (u16)requested;
            }
            block->owner = owner;
            return (u8 *)block + sizeof(memory_mcb);
        }
        block = next_block(block);
    }
    return 0;
}

int memory_free(void *pointer, u16 owner)
{
    memory_mcb *block = (memory_mcb *)memory_arena;
    memory_address end = arena_end();
    memory_address address = (memory_address)pointer;

    if (pointer == 0 || owner == 0 || !chain_is_valid() ||
        address < arena_start() + sizeof(memory_mcb) || address >= end) {
        return 0;
    }
    while ((memory_address)block < end) {
        if ((memory_address)block + sizeof(memory_mcb) == address) {
            if (block->owner != owner) {
                return 0;
            }
            block->owner = MEMORY_MCB_FREE;
            coalesce_free_blocks();
            return 1;
        }
        block = next_block(block);
    }
    return 0;
}

void memory_release_owner(u16 owner)
{
    memory_mcb *block = (memory_mcb *)memory_arena;
    memory_address end = arena_end();

    if (owner == 0 || !chain_is_valid()) {
        return;
    }
    while ((memory_address)block < end) {
        if (block->owner == owner) {
            block->owner = MEMORY_MCB_FREE;
        }
        block = next_block(block);
    }
    coalesce_free_blocks();
}
