#include "../src/kernel/memory.h"

typedef __UINTPTR_TYPE__ memory_address;

__declspec(dllexport) int memory_manager_test(void)
{
    u16 first_owner;
    u16 second_owner;
    u8 *first;
    u8 *second;
    void *largest;

    memory_initialize();
    first_owner = memory_create_owner();
    second_owner = memory_create_owner();
    if (first_owner == 0 || second_owner == 0 || first_owner == second_owner) {
        return 1;
    }

    first = (u8 *)memory_allocate(1, first_owner);
    second = (u8 *)memory_allocate(17, first_owner);
    if (first == 0 || second == 0 || ((memory_address)first & 15) != 0 ||
        ((memory_address)second & 15) != 0 || second <= first) {
        return 2;
    }
    first[0] = 0xA5;
    second[16] = 0x5A;
    if (first[0] != 0xA5 || second[16] != 0x5A ||
        memory_free(first, second_owner) ||
        memory_free(first + 1, first_owner) ||
        !memory_free(first, first_owner) ||
        memory_free(first, first_owner)) {
        return 3;
    }

    memory_release_owner(first_owner);
    memory_release_owner(second_owner);
    largest = memory_allocate(65520, first_owner);
    if (largest == 0 || memory_allocate(1, second_owner) != 0 ||
        memory_allocate(65521, second_owner) != 0 ||
        memory_allocate(0xFFFFFFFFu, second_owner) != 0) {
        return 4;
    }
    if (!memory_free(largest, first_owner)) {
        return 5;
    }

    first = (u8 *)memory_allocate(1024, first_owner);
    second = (u8 *)memory_allocate(1024, first_owner);
    if (first == 0 || second == 0 ||
        !memory_free(first, first_owner) ||
        !memory_free(second, first_owner) ||
        memory_allocate(2048, first_owner) == 0) {
        return 6;
    }

    memory_release_owner(first_owner);
    memory_release_owner(second_owner);
    return memory_allocate(65520, second_owner) != 0 ? 0 : 7;
}
