#ifndef MEMORY_H
#define MEMORY_H

#include "interrupts.h"

void memory_initialize(void);
void *memory_allocate(u32 bytes, u16 owner);
int memory_free(void *block, u16 owner);
void memory_release_owner(u16 owner);
u16 memory_create_owner(void);

#endif
