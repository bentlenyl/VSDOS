#include "interrupts.h"
#include "filesystem.h"
#include "memory.h"
#include "../drivers/disk.h"

#define VGA_WIDTH 80
#define VGA_HEIGHT 25
#define VGA_MEMORY ((volatile u16 *)0x000B8000)
#define VGA_CRTC_INDEX 0x3D4
#define VGA_CRTC_DATA 0x3D5
#define VGA_FRAMEBUFFER ((volatile u8 *)0x000A0000)
#define VGA_FRAMEBUFFER_SIZE (320 * 200)
#define VGA_FONT_SIZE 8192
#define COM1 0x3F8
#define SHELL_LOAD_ADDRESS 0x00200000
#define APP_LOAD_ADDRESS 0x00220000
#define APP_MAX_SIZE 0x00020000
#define SYS_WRITE 1
#define SYS_READ_KEY 2
#define SYS_READ_FILE 3
#define SYS_WRITE_FILE 4
#define SYS_TICKS 5
#define SYS_EXIT 6
#define SYS_LIST 7
#define SYS_DELETE 8
#define SYS_RENAME 9
#define SYS_MKDIR 10
#define SYS_RMDIR 11
#define SYS_RUN 12
#define SYS_CLEAR 13
#define SYS_WRITE_TEXT 14
#define SYS_TYPE_FILE 15
#define SYS_DRIVE 16
#define SYS_KERNEL_MEMORY_SIZE 17
#define SYS_KERNEL_STACK_TOP 18
#define SYS_GET_APP_ARGUMENTS 19
#define SYS_EXIT_CODE 20
#define SYS_MEMORY_ALLOCATE 21
#define SYS_MEMORY_FREE 22
#define SYS_VIDEO_SET_MODE 23
#define SYS_VIDEO_CLEAR 24
#define SYS_PROCESS_SPAWN 25
#define SYS_PROCESS_YIELD 26
#define SYS_PROCESS_PID 27
#define SYS_PROCESS_COUNT 28
#define SYS_PROCESS_KILL 29
#define SYS_PROCESS_WAIT 30
#define PROCESS_MAX 8
#define PROCESS_STACK_SIZE 2048

static u8 terminal_row;
static u8 terminal_column;
static u8 uart_ready;
static u8 graphics_mode;
static u8 vga_text_font[VGA_FONT_SIZE];
static char terminal_last_output_character;
static char current_drive_letter = 'A';
static char *syscall_file_buffer;
static u32 syscall_file_capacity;
static u32 syscall_file_length;
static u32 app_exit_code;
static char app_arguments[512];
static u32 app_arguments_length;
static u16 current_memory_owner;
static int run_app(const char *path, const char *arguments, u32 load_address);

enum {
    PROCESS_EMPTY = 0,
    PROCESS_READY = 1,
    PROCESS_BLOCKED = 2,
    PROCESS_RUNNING = 3,
    PROCESS_EXITED = 4
};

typedef struct {
    u8 state;
    u16 pid;
    u16 memory_owner;
    u16 parent_pid;
    u32 entry;
    u32 initial_stack;
    interrupt_frame context;
    u8 context_valid;
    u32 exit_code;
} process_task;

static process_task process_table[PROCESS_MAX];
static u32 process_next_pid = 1;
static u32 process_current = 0;
static interrupt_frame *process_dispatch_frame;
static u32 process_stacks[PROCESS_MAX][PROCESS_STACK_SIZE / sizeof(u32)];
static u32 app_copy_offset;
static u32 app_load_address;

extern void process_enter(u32 entry, u32 stack);

static void terminal_write_bytes(const char *text, u32 length);
static void terminal_write(const char *text);
static void terminal_write_char(char character);
static void terminal_clear(void);
static int video_set_mode(u32 mode);
static void video_clear(u8 color);
static void app_file_sink(const char *data, u32 length);

static void terminal_write_unsigned(u32 value)
{
    char digits[10];
    u8 count = 0;

    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value != 0);
    while (count != 0) {
        terminal_write_char(digits[--count]);
    }
}

static void terminal_write_hex(u32 value)
{
    static const char digits[] = "0123456789ABCDEF";
    int shift;

    terminal_write("0x");
    for (shift = 28; shift >= 0; shift -= 4) {
        terminal_write_char(digits[(value >> shift) & 0x0F]);
    }
}

static void syscall_file_sink(const char *data, u32 length)
{
    u32 available = syscall_file_capacity - syscall_file_length;
    u32 index;

    if (length > available) {
        length = available;
    }
    for (index = 0; index < length; ++index) {
        syscall_file_buffer[syscall_file_length + index] = data[index];
    }
    syscall_file_length += length;
}

static u32 process_find_slot(void)
{
    u32 index;

    for (index = 0; index < PROCESS_MAX; ++index) {
        if (process_table[index].state == PROCESS_EMPTY ||
            process_table[index].state == PROCESS_EXITED) {
            return index;
        }
    }
    return PROCESS_MAX;
}

static u32 process_find_by_pid(u32 pid)
{
    u32 index;

    for (index = 0; index < PROCESS_MAX; ++index) {
        if (process_table[index].state != PROCESS_EMPTY &&
            process_table[index].pid == pid) {
            return index;
        }
    }
    return PROCESS_MAX;
}

static u32 process_current_pid(void)
{
    if (process_current >= PROCESS_MAX) {
        return 0;
    }
    return process_table[process_current].pid;
}

static u32 process_make_initial_context(process_task *process)
{
    interrupt_frame *context = &process->context;

    context->edi = 0;
    context->esi = 0;
    context->ebp = 0;
    context->saved_esp = process->initial_stack;
    context->ebx = 0;
    context->edx = 0;
    context->ecx = 0;
    context->eax = 0;
    context->gs = 0x10;
    context->fs = 0x10;
    context->es = 0x10;
    context->ds = 0x10;
    context->interrupt_number = 0;
    context->error_code = 0;
    context->eip = process->entry;
    context->cs = 0x08;
    context->eflags = 0x202;
    process->context_valid = 1;
    return 1;
}

static u32 process_spawn(const char *path, const char *arguments,
    u32 load_address, u32 wait_for_exit)
{
    fs_entry entry;
    u32 slot;
    u32 owner;
    u32 parent = process_current_pid();
    u32 path_length = 0;
    u32 arguments_length = 0;
    u32 pid;

    if (!filesystem_find(path, &entry) || (entry.attributes & 0x10) != 0 ||
        entry.size == 0 || entry.size > APP_MAX_SIZE) {
        return 0;
    }
    slot = process_find_slot();
    if (slot >= PROCESS_MAX) {
        return 0;
    }
    owner = memory_create_owner();
    if (owner == 0) {
        return 0;
    }
    app_copy_offset = 0;
    app_load_address = load_address;
    if (!filesystem_read_file(&entry, app_file_sink)) {
        memory_release_owner(owner);
        return 0;
    }
    if (app_copy_offset != entry.size) {
        memory_release_owner(owner);
        return 0;
    }

    app_arguments_length = 0;
    while (path[path_length] != '\0' &&
           path_length < sizeof(app_arguments) - 2) {
        app_arguments[path_length] = path[path_length];
        ++path_length;
    }
    app_arguments[path_length++] = '\0';
    if (arguments != 0) {
        while (arguments[arguments_length] != '\0' &&
               path_length + arguments_length < sizeof(app_arguments) - 1) {
            app_arguments[path_length + arguments_length] =
                arguments[arguments_length];
            ++arguments_length;
        }
    }
    app_arguments[path_length + arguments_length] = '\0';
    app_arguments_length = path_length + arguments_length;

    pid = process_next_pid++;
    if (process_next_pid == 0) {
        process_next_pid = 1;
    }
    process_table[slot].state = PROCESS_READY;
    process_table[slot].pid = (u16)pid;
    process_table[slot].memory_owner = (u16)owner;
    process_table[slot].parent_pid = (u16)parent;
    process_table[slot].entry = load_address;
    process_table[slot].initial_stack =
        (u32)&process_stacks[slot][PROCESS_STACK_SIZE / sizeof(u32)];
    process_table[slot].context_valid = 0;
    process_table[slot].exit_code = 0;
    process_make_initial_context(&process_table[slot]);

    if (wait_for_exit && process_dispatch_frame != 0 &&
        process_current < PROCESS_MAX) {
        process_table[process_current].context =
            *process_dispatch_frame;
        process_table[process_current].context_valid = 1;
        process_table[process_current].context.eax = 0;
        process_table[process_current].state = PROCESS_BLOCKED;
        process_table[slot].state = PROCESS_RUNNING;
        process_current = slot;
        current_memory_owner = (u16)owner;
    }
    return pid;
}

static u32 process_count(void)
{
    u32 count = 0;
    u32 index;

    for (index = 0; index < PROCESS_MAX; ++index) {
        if (process_table[index].state != PROCESS_EMPTY &&
            process_table[index].state != PROCESS_EXITED) {
            ++count;
        }
    }
    return count;
}

void process_schedule(interrupt_frame *frame)
{
    u32 start;
    u32 index;

    if (process_current >= PROCESS_MAX) {
        return;
    }
    process_table[process_current].context = *frame;
    process_table[process_current].context_valid = 1;
    if (process_table[process_current].state == PROCESS_RUNNING) {
        process_table[process_current].state = PROCESS_READY;
    }

    start = (process_current + 1) % PROCESS_MAX;
    for (index = 0; index < PROCESS_MAX; ++index) {
        u32 candidate = (start + index) % PROCESS_MAX;
        process_task *task = &process_table[candidate];

        if (task->state == PROCESS_READY) {
            task->state = PROCESS_RUNNING;
            process_current = candidate;
            current_memory_owner = task->memory_owner;
            if (task->context_valid) {
                *frame = task->context;
            } else {
                process_make_initial_context(task);
                *frame = task->context;
            }
            return;
        }
    }
}

void syscall_dispatch(interrupt_frame *frame)
{
    const char *path;
    fs_entry entry;

    process_dispatch_frame = frame;
    switch (frame->eax) {
    case SYS_WRITE:
        if (frame->ebx != 0 && frame->ecx != 0) {
            terminal_write_bytes((const char *)frame->ebx, frame->ecx);
        }
        frame->eax = 0;
        break;
    case SYS_WRITE_TEXT:
        if (frame->ebx != 0 && frame->ecx != 0) {
            terminal_write_bytes((const char *)frame->ebx, frame->ecx);
        }
        frame->eax = 0;
        break;
    case SYS_TYPE_FILE:
        path = (const char *)frame->ebx;
        if (path == 0 || !filesystem_find(path, &entry) ||
            !filesystem_read_file(&entry, terminal_write_bytes)) {
            frame->eax = 0xFFFFFFFF;
        } else {
            frame->eax = 0;
        }
        break;
    case SYS_DRIVE:
        frame->eax = (u32)(u8)current_drive_letter;
        break;
    case SYS_KERNEL_MEMORY_SIZE: {
        extern char __kernel_start;
        extern char __kernel_end;
        frame->eax = (u32)&__kernel_end - (u32)&__kernel_start;
        break;
    }
    case SYS_KERNEL_STACK_TOP:
        frame->eax = 0x00090000;
        break;
    case SYS_READ_KEY: {
        u8 scan_code;
        frame->eax = keyboard_read_scancode(&scan_code) ? scan_code : 0;
        break;
    }
    case SYS_READ_FILE:
        path = (const char *)frame->ebx;
        syscall_file_buffer = (char *)frame->ecx;
        syscall_file_capacity = frame->edx;
        syscall_file_length = 0;
        if (path == 0 || syscall_file_buffer == 0 ||
            !filesystem_find(path, &entry) ||
            !filesystem_read_file(&entry, syscall_file_sink)) {
            frame->eax = 0xFFFFFFFF;
        } else {
            frame->eax = syscall_file_length;
        }
        break;
    case SYS_WRITE_FILE:
        path = (const char *)frame->ebx;
        if (path == 0 || frame->ecx == 0) {
            frame->eax = 0xFFFFFFFF;
        } else {
            frame->eax = filesystem_write_file(
                path, (const char *)frame->ecx, frame->edx) ? 0 : 0xFFFFFFFF;
        }
        break;
    case SYS_LIST:
        if (frame->ebx == 0 || frame->edx == 0 ||
            !filesystem_get_entry_in((const char *)frame->ebx, frame->ecx,
                (fs_entry *)frame->edx)) {
            frame->eax = 0xFFFFFFFF;
        } else {
            frame->eax = 0;
        }
        break;
    case SYS_DELETE:
        frame->eax = frame->ebx != 0 &&
            filesystem_delete_file((const char *)frame->ebx) ? 0 : 0xFFFFFFFF;
        break;
    case SYS_RENAME:
        frame->eax = frame->ebx != 0 && frame->ecx != 0 &&
            filesystem_rename_file((const char *)frame->ebx,
                (const char *)frame->ecx) ? 0 : 0xFFFFFFFF;
        break;
    case SYS_MKDIR:
        frame->eax = frame->ebx != 0 &&
            filesystem_make_directory((const char *)frame->ebx) ? 0 : 0xFFFFFFFF;
        break;
    case SYS_RMDIR:
        frame->eax = frame->ebx != 0 &&
            filesystem_remove_directory((const char *)frame->ebx) ? 0 : 0xFFFFFFFF;
        break;
    case SYS_RUN:
        frame->eax = frame->ebx != 0 &&
            run_app((const char *)frame->ebx,
                (const char *)frame->ecx, APP_LOAD_ADDRESS) ? 0 : 0xFFFFFFFF;
        break;
    case SYS_CLEAR:
        terminal_clear();
        frame->eax = 0;
        break;
    case SYS_TICKS:
        frame->eax = timer_get_ticks();
        break;
    case SYS_EXIT:
        app_exit_code = frame->ebx;
        frame->eax = 0;
        if (process_current < PROCESS_MAX &&
            process_table[process_current].pid != 0 &&
            process_table[process_current].memory_owner != 0) {
            process_task *finished = &process_table[process_current];
            u32 parent = process_find_by_pid(finished->parent_pid);
            finished->exit_code = frame->ebx;
            finished->state = PROCESS_EXITED;
            if (finished->memory_owner != 0) {
                memory_release_owner(finished->memory_owner);
            }
            if (parent < PROCESS_MAX) {
                process_task *parent_task = &process_table[parent];
                if (parent_task->context_valid) {
                    *frame = parent_task->context;
                    parent_task->state = PROCESS_READY;
                    process_current = parent;
                    current_memory_owner = parent_task->memory_owner;
                }
            }
        }
        break;
    case SYS_GET_APP_ARGUMENTS: {
        char *destination = (char *)frame->ebx;
        u32 capacity = frame->ecx;
        u32 length = app_arguments_length;
        if (destination == 0 || capacity == 0) {
            frame->eax = 0xFFFFFFFF;
            break;
        }
        if (length >= capacity) {
            length = capacity - 1;
        }
        for (u32 index = 0; index < length; ++index) {
            destination[index] = app_arguments[index];
        }
        destination[length] = '\0';
        frame->eax = length;
        break;
    }
    case SYS_EXIT_CODE:
        frame->eax = app_exit_code;
        break;
    case SYS_MEMORY_ALLOCATE:
        frame->eax = (u32)memory_allocate(frame->ebx, current_memory_owner);
        break;
    case SYS_MEMORY_FREE:
        frame->eax = memory_free((void *)frame->ebx, current_memory_owner)
            ? 0 : 0xFFFFFFFF;
        break;
    case SYS_PROCESS_SPAWN:
        frame->eax = process_spawn((const char *)frame->ebx,
            (const char *)frame->ecx, APP_LOAD_ADDRESS, 0);
        break;
    case SYS_PROCESS_YIELD:
        process_schedule(frame);
        frame->eax = 0;
        break;
    case SYS_PROCESS_PID:
        frame->eax = process_current_pid();
        break;
    case SYS_PROCESS_COUNT:
        frame->eax = process_count();
        break;
    case SYS_PROCESS_KILL: {
        u32 killed = process_find_by_pid(frame->ebx);
        if (killed >= PROCESS_MAX) {
            frame->eax = 0xFFFFFFFF;
        } else {
            process_task *task = &process_table[killed];
            if (task->memory_owner != 0) {
                memory_release_owner(task->memory_owner);
            }
            task->exit_code = frame->ecx;
            task->state = PROCESS_EXITED;
            if (killed == process_current) {
                u32 parent = process_find_by_pid(task->parent_pid);
                if (parent < PROCESS_MAX &&
                    process_table[parent].context_valid) {
                    *frame = process_table[parent].context;
                    process_table[parent].state = PROCESS_READY;
                    process_current = parent;
                    current_memory_owner =
                        process_table[parent].memory_owner;
                }
            }
            frame->eax = 0;
        }
        break;
    }
    case SYS_PROCESS_WAIT: {
        u32 waited = process_find_by_pid(frame->ebx);
        if (waited >= PROCESS_MAX) {
            frame->eax = 0xFFFFFFFF;
        } else {
            frame->eax = process_table[waited].exit_code;
        }
        break;
    }
    case SYS_VIDEO_SET_MODE:
        frame->eax = video_set_mode(frame->ebx) ? 0 : 0xFFFFFFFF;
        break;
    case SYS_VIDEO_CLEAR:
        if (!graphics_mode) {
            frame->eax = 0xFFFFFFFF;
        } else {
            video_clear((u8)frame->ebx);
            frame->eax = 0;
        }
        break;
    default:
        frame->eax = 0xFFFFFFFF;
        break;
    }
}

static void app_file_sink(const char *data, u32 length)
{
    u32 index;
    volatile u8 *destination = (volatile u8 *)app_load_address;

    if (app_copy_offset + length > APP_MAX_SIZE) {
        length = APP_MAX_SIZE - app_copy_offset;
    }
    for (index = 0; index < length; ++index) {
        destination[app_copy_offset + index] = (u8)data[index];
    }
    app_copy_offset += length;
}

static int run_app(const char *path, const char *arguments, u32 load_address)
{
    fs_entry entry;
    u32 slot;
    u32 pid;
    u16 previous_memory_owner;
    void (*entry_point)(void);
    u32 path_length = 0;
    u32 arguments_length = 0;

    if (!filesystem_find(path, &entry) || (entry.attributes & 0x10) != 0 ||
        entry.size == 0 || entry.size > APP_MAX_SIZE) {
        return 0;
    }
    app_copy_offset = 0;
    app_load_address = load_address;
    app_exit_code = 0;
    while (path[path_length] != '\0' && path_length < sizeof(app_arguments) - 2) {
        app_arguments[path_length] = path[path_length];
        ++path_length;
    }
    app_arguments[path_length++] = '\0';
    if (arguments != 0) {
        while (arguments[arguments_length] != '\0' &&
               path_length + arguments_length < sizeof(app_arguments) - 1) {
            app_arguments[path_length + arguments_length] =
                arguments[arguments_length];
            ++arguments_length;
        }
    }
    app_arguments[path_length + arguments_length] = '\0';
    app_arguments_length = path_length + arguments_length;
    if (!filesystem_read_file(&entry, app_file_sink)) {
        return 0;
    }
    if (app_copy_offset != entry.size) {
        return 0;
    }
    if (load_address == SHELL_LOAD_ADDRESS) {
        slot = process_find_slot();
        if (slot >= PROCESS_MAX) {
            return 0;
        }
        process_table[slot].state = PROCESS_RUNNING;
        process_table[slot].pid = process_next_pid++;
        if (process_next_pid == 0) {
            process_next_pid = 1;
        }
        process_table[slot].memory_owner = 0;
        process_table[slot].parent_pid = 0;
        process_table[slot].entry = load_address;
        process_table[slot].initial_stack =
            (u32)&process_stacks[slot][PROCESS_STACK_SIZE / sizeof(u32)];
        process_table[slot].context_valid = 0;
        process_table[slot].exit_code = 0;
        process_make_initial_context(&process_table[slot]);
        process_current = slot;
        previous_memory_owner = current_memory_owner;
        current_memory_owner = 0;
        entry_point = (void (*)(void))load_address;
        entry_point();
        current_memory_owner = previous_memory_owner;
        return 1;
    }

    pid = process_spawn(path, arguments, load_address, 1);
    if (pid == 0) {
        return 0;
    }
    slot = process_find_by_pid(pid);
    if (slot >= PROCESS_MAX) {
        return 0;
    }
    process_enter(load_address, process_table[slot].initial_stack);
    return 1;
}

static inline void outb(u16 port, u8 value)
{
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline u8 inb(u16 port)
{
    u8 value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void vga_set_font_memory_access(void)
{
    outb(0x3C4, 0x02);
    outb(0x3C5, 0x04);
    outb(0x3C4, 0x04);
    outb(0x3C5, 0x07);
    outb(0x3CE, 0x04);
    outb(0x3CF, 0x02);
    outb(0x3CE, 0x05);
    outb(0x3CF, 0x00);
    outb(0x3CE, 0x06);
    outb(0x3CF, 0x04);
}

static void vga_save_text_font(void)
{
    u32 index;

    vga_set_font_memory_access();
    for (index = 0; index < VGA_FONT_SIZE; ++index) {
        vga_text_font[index] = VGA_FRAMEBUFFER[index];
    }
}

static void vga_restore_text_font(void)
{
    u32 index;

    vga_set_font_memory_access();
    for (index = 0; index < VGA_FONT_SIZE; ++index) {
        VGA_FRAMEBUFFER[index] = vga_text_font[index];
    }
}

static void vga_write_registers(u8 misc, const u8 *sequencer,
    const u8 *crtc, const u8 *graphics, const u8 *attribute)
{
    u8 index;

    outb(0x3C4, 0x00);
    outb(0x3C5, 0x01);
    outb(0x3C2, misc);

    for (index = 1; index < 5; ++index) {
        outb(0x3C4, index);
        outb(0x3C5, sequencer[index]);
    }

    outb(0x3D4, 0x11);
    outb(0x3D5, (u8)(inb(0x3D5) & 0x7F));
    for (index = 0; index < 25; ++index) {
        outb(0x3D4, index);
        outb(0x3D5, crtc[index]);
    }

    for (index = 0; index < 9; ++index) {
        outb(0x3CE, index);
        outb(0x3CF, graphics[index]);
    }

    for (index = 0; index < 21; ++index) {
        inb(0x3DA);
        outb(0x3C0, index);
        outb(0x3C0, attribute[index]);
    }
    inb(0x3DA);
    outb(0x3C0, 0x20);

    outb(0x3C4, 0x00);
    outb(0x3C5, sequencer[0]);
}

static void video_set_mode_13h(void)
{
    static const u8 sequencer[5] = { 0x03, 0x01, 0x0F, 0x00, 0x0E };
    static const u8 crtc[25] = {
        0x5F, 0x4F, 0x50, 0x82, 0x54, 0x80, 0xBF, 0x1F,
        0x00, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x9C, 0x0E, 0x8F, 0x28, 0x40, 0x96, 0xB9, 0xA3, 0xFF
    };
    static const u8 graphics[9] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x05, 0x0F, 0xFF
    };
    static const u8 attribute[21] = {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
        0x41, 0x00, 0x0F, 0x00, 0x00
    };

    vga_write_registers(0x63, sequencer, crtc, graphics, attribute);
}

static void video_set_mode_03h(void)
{
    static const u8 sequencer[5] = { 0x03, 0x00, 0x03, 0x00, 0x02 };
    static const u8 crtc[25] = {
        0x5F, 0x4F, 0x50, 0x82, 0x55, 0x81, 0xBF, 0x1F,
        0x00, 0x4F, 0x0D, 0x0E, 0x00, 0x00, 0x00, 0x50,
        0x9C, 0x0E, 0x8F, 0x28, 0x1F, 0x96, 0xB9, 0xA3, 0xFF
    };
    static const u8 graphics[9] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x0E, 0x00, 0xFF
    };
    static const u8 attribute[21] = {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
        0x08, 0x00, 0x0F, 0x00, 0x00
    };

    vga_write_registers(0x67, sequencer, crtc, graphics, attribute);
}

static int video_set_mode(u32 mode)
{
    if (mode == 0x13) {
        if (!graphics_mode) {
            vga_save_text_font();
        }
        video_set_mode_13h();
        graphics_mode = 1;
        video_clear(0);
        return 1;
    }
    if (mode == 0x03) {
        video_set_mode_03h();
        if (graphics_mode) {
            vga_restore_text_font();
            video_set_mode_03h();
        }
        graphics_mode = 0;
        terminal_clear();
        return 1;
    }
    return 0;
}

static void video_clear(u8 color)
{
    u32 index;

    for (index = 0; index < VGA_FRAMEBUFFER_SIZE; ++index) {
        VGA_FRAMEBUFFER[index] = color;
    }
}

static void terminal_update_cursor(void)
{
    u16 position = (u16)terminal_row * VGA_WIDTH + terminal_column;

    outb(VGA_CRTC_INDEX, 0x0F);
    outb(VGA_CRTC_DATA, (u8)position);
    outb(VGA_CRTC_INDEX, 0x0E);
    outb(VGA_CRTC_DATA, (u8)(position >> 8));
}

static void serial_initialize(void)
{
    outb(COM1 + 7, 0x55);
    if (inb(COM1 + 7) != 0x55) {
        return;
    }
    outb(COM1 + 7, 0xAA);
    if (inb(COM1 + 7) != 0xAA) {
        return;
    }

    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 0x01);
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);
    outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x0B);
    uart_ready = 1;
}

static void serial_write_byte(char character)
{
    u32 timeout = 100000;

    if (!uart_ready) {
        return;
    }
    while (timeout != 0 && (inb(COM1 + 5) & 0x20) == 0) {
        --timeout;
    }
    if (timeout == 0) {
        uart_ready = 0;
        return;
    }
    outb(COM1, (u8)character);
}

static void serial_write_char(char character)
{
    if (!uart_ready) {
        return;
    }
    if (character == '\n') {
        serial_write_byte('\r');
    }
    if (character >= 'a' && character <= 'z') {
        character = (char)(character - 'a' + 'A');
    }
    serial_write_byte(character);
}

static void terminal_scroll(void)
{
    u32 row;
    u32 column;

    for (row = 1; row < VGA_HEIGHT; ++row) {
        for (column = 0; column < VGA_WIDTH; ++column) {
            VGA_MEMORY[(row - 1) * VGA_WIDTH + column] =
                VGA_MEMORY[row * VGA_WIDTH + column];
        }
    }
    for (column = 0; column < VGA_WIDTH; ++column) {
        VGA_MEMORY[(VGA_HEIGHT - 1) * VGA_WIDTH + column] =
            (u16)0x0700 | ' ';
    }
    terminal_row = VGA_HEIGHT - 1;
    terminal_update_cursor();
}

static void terminal_write_char(char character)
{
    serial_write_char(character);

    if (character == '\r') {
        terminal_column = 0;
        terminal_update_cursor();
        return;
    }
    if (character == '\n') {
        terminal_column = 0;
        ++terminal_row;
    } else if (character == '\b') {
        u16 position = (u16)terminal_row * VGA_WIDTH + terminal_column;

        if (position != 0) {
            if (terminal_column == 0) {
                --terminal_row;
                terminal_column = VGA_WIDTH;
            }
            --terminal_column;
            VGA_MEMORY[terminal_row * VGA_WIDTH + terminal_column] =
                (u16)0x0700 | ' ';
        }
        terminal_update_cursor();
        return;
    } else {
        VGA_MEMORY[terminal_row * VGA_WIDTH + terminal_column] =
            (u16)0x0700 | (u8)character;
        ++terminal_column;
    }

    if (terminal_column == VGA_WIDTH) {
        terminal_column = 0;
        ++terminal_row;
    }
    if (terminal_row >= VGA_HEIGHT) {
        terminal_scroll();
    }
    terminal_update_cursor();
}

static void terminal_write(const char *text)
{
    while (*text != '\0') {
        terminal_write_char(*text);
        ++text;
    }
}

static void terminal_write_bytes(const char *text, u32 length)
{
    u32 index;

    for (index = 0; index < length; ++index) {
        char character = text[index];

        if (character == '\b') {
            terminal_write_char(character);
            continue;
        }
        if (character == '\n' && terminal_last_output_character != '\r') {
            serial_write_byte('\r');
        }
        serial_write_byte(character);
        terminal_last_output_character = character;

        if (character == '\r') {
            terminal_column = 0;
        } else if (character == '\n') {
            terminal_column = 0;
            ++terminal_row;
        } else {
            VGA_MEMORY[terminal_row * VGA_WIDTH + terminal_column] =
                (u16)0x0700 | (u8)character;
            ++terminal_column;
        }
        if (terminal_column == VGA_WIDTH) {
            terminal_column = 0;
            ++terminal_row;
        }
        if (terminal_row >= VGA_HEIGHT) {
            terminal_scroll();
        }
    }
    terminal_update_cursor();
}

static void terminal_clear(void)
{
    u32 cell;

    for (cell = 0; cell < VGA_WIDTH * VGA_HEIGHT; ++cell) {
        VGA_MEMORY[cell] = (u16)0x0700 | ' ';
    }
    terminal_row = 0;
    terminal_column = 0;
    terminal_update_cursor();
}



void kernel_exception(const interrupt_frame *frame)
{
    terminal_write("\n\n*** KERNEL EXCEPTION ***\nVector: ");
    terminal_write_unsigned(frame->interrupt_number);
    terminal_write("  Error: ");
    terminal_write_hex(frame->error_code);
    terminal_write("\nInstruction: ");
    terminal_write_hex(frame->eip);
    terminal_write("\nSystem halted.\n");

    for (;;) {
        __asm__ volatile ("cli; hlt");
    }
}

void kernel_main(u32 boot_information)
{
    u8 initial_row = (u8)boot_information;
    u8 bios_drive = (u8)(boot_information >> 8);
    int disk_initialized;

    if (initial_row >= VGA_HEIGHT) {
        initial_row = 0;
    }
    terminal_row = (u8)initial_row;
    memory_initialize();
    serial_initialize();
    terminal_write("[ OK ] 32-BIT PROTECTED MODE KERNEL STARTED\n");
    terminal_write("[ OK ] VGA TEXT CONSOLE READY\n");
    if (uart_ready) {
        terminal_write("[ OK ] COM1 SERIAL LOGGER READY\n");
    } else {
        terminal_write("[INFO] COM1 UNAVALIBLE; USING VGA CONSOLE\n");
    }
    interrupts_initialize();
    terminal_write("[ OK ] IDT EXCEPTIONS AND PIC INTERRUPTS READY\n");
    terminal_write("[ OK ] PIT TIMER AT 100 Hz; KEYBOARD ON IRQ1\n");
    interrupts_enable();
    disk_initialized = disk_initialize(bios_drive);
    if (disk_initialized && filesystem_mount()) {
        current_drive_letter = disk_drive_letter();
        terminal_write("[ OK ] FAT12 VOLUME MOUNTED FROM ");
        if (disk_is_floppy()) {
            terminal_write("floppy drive ");
        } else {
            terminal_write("IDE hard disk ");
        }
        terminal_write_char(current_drive_letter);
        terminal_write("\n");
    } else {
        if (bios_drive < 0x80 && !disk_initialized) {
            terminal_write("[FAIL] FLOPPY INITIALIZATION ERROR STAGE ");
            terminal_write_unsigned(disk_floppy_initialization_error());
            terminal_write("\n");
        } else {
            terminal_write("[FAIL] FAT-12 VOLUME UNAVALIBLE; DIR AND TYPE DISABLED\n");
        }
    }
    if (!run_app("\\COMMAND.APP", 0, SHELL_LOAD_ADDRESS)) {
        terminal_write("[FAIL] COMMAND.APP COULD NOT BE STARTED\n");
        for (;;) {
            interrupts_wait();
        }
    }
}
