# VSDOS
32-Bit DOS-Like OS that's somewhat inspired by Linux. Function and behavior is extremely close to DOS but with some advantages of 32-Bit Protected Mode and features that DOS didn't come with.

# BUILD TOOLS NEEDED
[NASM](https://www.nasm.us/pub/nasm/releasebuilds/3.02 "NASM"), [LLVM Clang](https://github.com/llvm/llvm-project/releases/tag/llvmorg-18.1.8 "LLVM Clang"), [QEMU](https://sourceforge.net/app/qemu/ "QEMU").

# HOW TO BUILD (WINDOWS ONLY)
1: Download the project and extract it into a folder.
2: Install the build tools needed.
3: Run build.bat.

# HOW TO RUN IN VIRTUALBOX
You need a VM with a floppy drive. Put the built .img file into the floppy slot, and reboot.

# COMMANDS
- Help: Shows all commands.
- Ver: Prints the OS version (Pretty inaccurate).
- Cls: Clears screen.
- Echo: Repeats whatever you type after (eg. echo hello prints hello).
- Dir: Prints all files and folders in directory.
- Type: Prints contents of whatever file you type after (eg. type hello.txt prints text inside hello.txt).
- Write: Makes a file (eg. write hello.txt makes hello.txt).
- Del: Deletes a file (eg. del hello.txt deletes hello.txt).
- Ren: Renames a file (eg. ren hello.txt hello2.txt).
- Md: Makes a directory (eg. md hello makes hello as a folder).
- Rd: Removes a directory (eg. rd hello deletes hello folder).
- Cd: Changes directory that you're in (eg. cd hello takes you into hello folder).
- Time: Shows uptime.
- Mem: Prints kernel memory info.
- Panic: Makes the kernel panic (used as a test of error handling).
- Run: Loads and runs a flat 32-bit .APP from FAT12.
- Call: Runs a batch file from the shell (eg. call setup.bat).

# APPLICATION API AND SDK
The SDK and application API let you make apps for the OS. The API folder works standalone from the OS, so you don't need the OS source code to develop an app. Apps call int 0x80 API through SDK runtime. MAIN.APP is a 320x200 Hello World starter app that you can develop your app off of. SDK applications support command-line arguments, normal integer exit codes, filesystem operations, keyboard input, line editing, timers, screen clearing, and application launching.

Applications can allocate and free DOS-style paragraph memory blocks with `vsdos_alloc(bytes)` and `vsdos_free(block)`. The kernel uses a 64 KiB heap, uses MCB-like headers, and automatically reclaims an app's blocks when it quits. Allocation will return `NULL` on failure. This is similar to DOS-style block allocation. It does not add virtual address spaces or page protection.

The SDK also provides VGA mode 13h graphics: call `vsdos_video_set_mode(VSDOS_VIDEO_MODE_320X200_256)` for a 320x200, 256-color framebuffer, then use `vsdos_video_put_pixel(x, y, color)` / `vsdos_video_get_pixel(x, y)` or write directly through `vsdos_video_framebuffer()`. Pixel coordinates are zero-based; out-of-range pixel operations return `VSDOS_ERROR`. `vsdos_video_clear(color)` fills the graphics screen, and `vsdos_video_set_mode(VSDOS_VIDEO_MODE_TEXT)` restores the 80x25 text console. Unsupported modes and clearing outside graphics mode return `VSDOS_ERROR`. Graphics mode is automatically restored to text mode when an application returns.
