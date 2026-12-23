# 1 | What you are writing

Your application is a file of Z80 machine code that KonaOS can load, call and retire. You can put an editor on the card, run it from the shell and replace it tomorrow without rebuilding the operating system. Its EXE is a KEX2 container. Inside are a primary image and a description of what that image needs to run. A larger program can carry as many as eight additional DATA or CODE segments.

### One foreground program

Follow a shell command through a launch. The shell asks KonaOS to run the file and supplies a command tail. The loader checks the EXE, prepares the child’s working map and stack, and transfers control to its entry point. In an ordinary SDK build, startup turns the tail into arguments and calls your C `main`. While the editor runs, the shell is suspended. When `main` returns, the runtime passes its status to KonaOS, which restores the shell at the call that launched the editor.

An editor can launch a converter of its own. The editor then waits with its document and open handles intact. That makes a child useful for an operation that should finish before editing resumes. A sound preview that must continue while the user types needs a different design. Keep the interface and playback service in the same program, use the appropriate clock for delivery and give the foreground time to refill. Interrupts and deferred events can arrive during execution. There is no background process scheduler to run the editor’s loop for it.

### The memory you actually receive

The Z80 sees 64 KiB at once. KonaOS supplies seven 8 KiB home pages below E000h and keeps the common top page visible across mappings. The seven pages provide 56 KiB of backing. Startup stubs, the primary image, its zero-filled data, the permanent stack and any declared mapping zones all have claims on the corresponding addresses. The primary image loads at 0100h. The entry address is 0100h plus the entry offset recorded in the EXE.

For a small utility you can let the build tools place everything permanently. A normal C pointer can then name the same buffer for the lifetime of that buffer. Suppose the editor later needs a dictionary larger than the available permanent space. It can keep the dictionary in an extended object and expose a portion in a DATA zone. To save a bookmark in that dictionary, retain the object identity and the byte offset. An address in the zone would identify whatever portion was visible the next time the user visited that bookmark.

A CODE zone does a similar job for instructions. The SDK’s permanent crossing code shows a segment’s pages, calls the routine and restores the preceding mapping on return. A disjoint DATA zone can keep the dictionary page visible during that call. You choose which logical intervals the program needs together. The loader obtains the physical backing. [Chapter 4](#ch4) works through the address arithmetic, and [chapter 8](#ch8) shows the preparation, opening and release of a view.

### What comes with the executable

The SDK supplies startup, a compact C runtime and wrappers for the system interfaces. Its program rule links the required archive members into the EXE. Strings, integer formatting and buffered files are available to a utility. An application that needs a text surface, a graphics renderer, a music player or a resource catalog selects the corresponding libraries. Budget their working storage alongside your own. For workspace, many programs use a fixed buffer in BSS and set its nonzero defaults during initialization. Extended storage has its own explicit allocation interface.

### Where an operation belongs

| If the operation concerns… | Its owner | What the application should retain |
| --- | --- | --- |
| Who may use a display, sound card or serial port | Provider, reached through a binding | A live session and the capabilities it actually negotiated |
| Which file a name denotes, who owns a handle, which pages a process can display | Namespace router, nucleus and relevant provider | The returned identity with its type and lifetime |
| Which pixels make a glyph or when a musical note ends | SDK library in the process | Layout, playback state and any backing data the library borrows |
| Which document is selected, when to save, how to present an error | Application | A model that can reconstruct the user’s work after a redraw or a failed operation |

The distinction matters when you budget a program. A tracker and a command-line utility can run on the same system image. Both reach the sound provider through the nucleus, but only the tracker needs to link a decoder. Its code belongs in the tracker’s link map and its playback buffers belong in the tracker’s memory budget.

### Three kinds of address

A CPU load names one of 65,536 logical byte addresses. The LS612 mapper selects which physical 8 KiB page supplies the byte. A V9958 display operation instead names a location in video memory. A file seek names an offset in a provider object. All three may be written as small integers. Only the first is suitable for a C pointer, and then only under the mapping that gives it meaning.

This is why a picture viewer can handle a file larger than its visible address space. The viewer holds a file offset in a 32-bit value, reads a bounded strip into addressable memory, and transfers the strip to VRAM. At no instant does a pointer need to cover the whole file. The program retains the file handle and next offset between strips. It can discard the temporary pointer after each transfer.

### Which contract is portable?

Write ordinary utilities against the file, console and process interfaces. Query the console before assuming cell geometry. For direct graphics or sound, acquire the session and inspect the reported backend. A raw I/O instruction addresses a specific machine at a specific moment. The fact that an application can issue the instruction does not grant it exclusive use of that port. KonaOS relies on cooperating native software. Map and descriptor admission rules serve reliable execution, while native code still has considerable power over the hardware.

Driver modules, personality images and application EXEs have distinct jobs. Extend a provider when clients must share new hardware or a new protocol. Use an EXE for application policy. A personality replaces the running environment after a successful takeover and requires its own recovery plan. Most programs, including those that use direct video or audio, belong in an EXE.

# 2 | Your first hour with KonaOS

The first useful milestone is to type a command, see your own code interpret an argument and get the shell prompt back. That round trip tests the host tools, image format, loader, C startup and console. This chapter builds ARGVIEW, a small program whose output you can predict before you run it.

### Getting started on the host

Have GNU Make, Python 3 and the SDCC 4.5 Z80 toolchain available. Unpack the 0.2.0 SDK. If working from the KonaOS checkout, `make sdk KOS_JOBS=1` builds it under `build/sys/kos-sdk-0.2.0`. Set the path below to the actual kit directory on your machine. Run these commands in a host terminal, starting from a directory where you keep new applications.

~~~sh
export KOS_SDK_ROOT=/absolute/path/to/kos-sdk-0.2.0
cat "$KOS_SDK_ROOT/VERSION"
sdcc --version
mkdir argview
cd argview
~~~

The kit should report `0.2.0 abi 3`, and the compiler should identify the Z80 among its targets. You can work outside the OS checkout. The kit’s `template` directory contains a working Hello program and Makefile if you want an independent test of your installation. For ARGVIEW, create the two files below in the new directory.

### Two files make an application

Save the C listing as `argview.c`. The program accepts an empty command tail as a normal input. With any words present, `argv[0]` is the first supplied word, so check `argc` before printing it. Returning zero hands a success status back through SDK startup.

~~~c
#include "kos.h"

int main(int argc, char **argv)
{
    printf("words=%u\r\n", (unsigned int)argc);
    if (argc > 0)
        printf("first=[%s]\r\n", argv[0]);
    return 0;
}
~~~

Save the following as `Makefile` alongside the C source. The program rule brings in startup and the compact runtime, links the image, and invokes the packer.

~~~make
include $(KOS_SDK_ROOT)/mk/kos.mk
$(eval $(call exe_program,argview,.,argview.c,STACK=256))
.DEFAULT_GOAL := argview
~~~

### Build and inspect the EXE

~~~sh
make argview
python3 "$KOS_SDK_ROOT/tools/exepack.py" validate build/user/argview.exe
python3 "$KOS_SDK_ROOT/tools/exepack.py" dump build/user/argview.exe
~~~

Read the identity fields before interpreting the sizes. This edition targets **KEX2 format 4, ABI 3, board 1**. KEX2 is the magic string. Its final character is not the format-version field. Keep the dump and the program map with the binary when comparing builds. The loader sees a packed image with an entry offset and declared storage needs. It never sees a source filename.

### Run it and read the result

**On a board.** Copy `build/user/argview.exe` to the root of the card as `ARGVIEW.EXE`. At the KonaOS shell enter `/fs/ARGVIEW.EXE north`. At the recovery monitor the equivalent command is `X /fs/ARGVIEW.EXE north`. Using the full card path removes the search path and current directory from this first test.

**In the emulator.** From the host project directory, set `KOS_MAME` to the path of the Zephyr-80 emulator bundle, then run the command below. Make stages the EXE in a card directory and starts it through the emulated shell. With a standalone MAME binary, also supply `KOS_FLASH` and `KOS_MAME_PLUGINS` for the matching image and plugin directory. The exit option ends this test when the program returns to the prompt.

~~~sh
make run KOS_MAME="$KOS_MAME" KOS_RUN_ARGS=north KOS_RUN_EXIT=1
~~~

ARGVIEW should print these two lines.

~~~text
words=1
first=[north]
~~~

Run it again without `north`. On the board, enter just `/fs/ARGVIEW.EXE`. On the host, repeat the Make command with `KOS_RUN_ARGS=`. This time the only line from ARGVIEW should be `words=0`. That second run checks a detail a Hello program cannot show you. Startup leaves the executable name out of the argument vector. If you later port a utility that starts looking for options at `argv[1]`, its first option will disappear.

### When the first run stops short

| Last thing that worked | What to inspect next |
| --- | --- |
| The compiler starts, but Make cannot find the rules or a public header | Check `KOS_SDK_ROOT` in this terminal. It must contain `mk/kos.mk` and `include/kos.h`. |
| Compilation succeeds, but placement or packing fails | Read the first refusal. Check for writable static data that needs an initializer copy, then compare image, BSS and stack with [the geometry rules](#app-c). |
| The EXE validates on the host, but the command never reaches main | Check the staged 8.3 name and absolute path, then the ABI and board in the packer dump. Runtime allocation can still fail for a valid file. |
| Your program prints its first line, then an SDK call fails | Record the operation and its return value. Use [Appendix B](#app-b) for errno and the SDK Reference for the call’s count, status or EOF convention. |

Keep the validated EXE and its matching map together. If you change the program, rebuild and restage before comparing the next result. [Chapter 17](#ch17) takes the same evidence into a debugger or a board bring-up session.

# 3 | Process entry, arguments and exit

At the instant of entry there is no C argument vector. HL points to 0080h in the process’s low page. A byte there identifies startup-block version 1. The next byte gives the raw tail length, zero through 123. The tail follows at offset two and is NUL-terminated. Bytes 00FEh and 00FFh supply the standard output and input channels. The loader has already established the working map, installed low stubs, cleared declared BSS and prepared a stack in permanent memory. It transfers control to 0100h plus the header’s entry offset.

@plate lifetime

### From a tail to argv

SDK startup copies the low bytes into permanent program storage before the first service crossing. It initializes the segment support needed by the executable and splits the private copy. `main` receives up to sixteen supplied arguments. The executable name occupies no slot. A parser ported from another C environment should start its option loop at zero, and use `argc` as the limit.

| Raw tail | Supplied words | Reason |
| --- | --- | --- |
| `-q "side one"` | `-q` and `side one` | A quoted space belongs to the word |
| `a" b"c` | One word, `a bc` | Adjacent pieces concatenate |
| `"" end` | Empty string, then `end` | An empty quoted argument still occupies a slot |
| `one\ two` | One word, `one two` | Outside quotes, backslash quotes the next byte |

Space and tab delimit ordinary words. Single quotes preserve literal text. Inside double quotes the special backslash cases are a double quote and another backslash. An unmatched quote consumes through the end of the tail. A launcher that needs to reject malformed input must impose that policy before invoking the child. In particular, quoting on the host shell, quoting inside a Make variable and quoting the KonaOS argument tail are separate operations.

The public `splitargs` helper edits the supplied buffer and records pointers into it. It returns the **total** words found even when it stores fewer pointers than that total. SDK startup clamps its `argc` to the stored capacity. A caller using `splitargs` directly must do the same. No extra null pointer sentinel is promised. Keep the mutable buffer alive as long as any argument pointer is still in use.

### Running a child

`run(path, args)` accepts a path and a raw tail. The nucleus resolves and opens the executable, checks the load plan, obtains the child’s pages, prepares its segments and closes the load source before suspending the parent. The child receives its own stack and handle identities, a copy of the current working directory, and fresh standard bindings to the console when available. The parent retains its own bindings, cursor positions, object pages and continuation. The standard output and input bindings normally occupy 1 and 2, respectively. Missing console publications or exhausted rows can leave startup with partial standard bindings.

A child that edits a file on the same card may therefore need a provider slot still held by the suspended parent. Release unneeded card files before calling `run`. To hand the child a document, pass its name and an explicit position or selection. A number printed from the parent’s file handle has no cross-process meaning. The same reasoning applies to XMEM handles and prepared view identities.

### Returning to the caller

Returning from `main` passes its status to the SDK exit path. The runtime attempts buffered output, then performs EXIT. Check important flush and close results while the application can still choose a status. The cleanup attempted by `exit` does not convert ignored errors into a different result. At normal child exit the nucleus tears down its resources and restores the parent’s saved map and stack. A parent suspended inside a segmented call resumes in the exact mapping it left.

At the assembly gate, carry distinguishes a refused EXEC from a returned child status. With carry clear, HL is the child’s entire 16-bit status. The C `run` wrapper presents a signed 16-bit value and can represent a high-bit child status as negative. **Recommended convention:** use small nonnegative exit codes for tools that will call each other through the C wrapper. Reserve their meaning in the program’s own documentation.

A custom startup uses `NO_CRT0=1` and names its entry symbol with `ENTRY`. It assumes responsibility for argument copying, compiler startup needs and any veneer-cache initialization its libraries expect. A bare `RET` at process entry reaches a loader-supplied trap and yields EFAULT. Explicit EXIT is the supported return to the parent. The return trap is especially helpful when diagnosing a small assembly utility that appears to finish its real work successfully.

# 4 | The working map

A logical address locates a byte in the current map. To find that byte again after a mapping change, you also need its backing page. The mapper divides a 16-bit logical address into a three-bit window number and a thirteen-bit in-page offset. Each of eight windows displays one physical 8 KiB page. The board provides 64 pages of ROM and 64 of SRAM, 512 KiB of each. Switching a window changes what occupies a logical interval; it does not copy that interval’s bytes.

@plate map

For example, 6A35h is in window 3, which starts at 6000h. The byte is at offset 0A35h within whichever page is displayed there. If a DATA view changes only window 3, the pointer value 6A35h survives as a number and can immediately denote a different object. If a program records an object handle and byte offset instead, the program can ask for the correct view when it needs the byte again.

### Home, permanent and common

A process begins with seven primary pages and a common top page. The low 256 bytes carry stubs and startup material. The primary payload begins at 0100h. An ordinary caller buffer must lie wholly within 0100h–DFFFh. An ordinary RST 30h argument record has a tighter requirement: the entire record lies in 0100h–1FFFh. The SDK arranges low marshalling storage for its calls. The permanent application stack descends from its declared exclusive top, normally E000h.

Common memory at E000h–FFFFh stays visible across working and system contexts. The crossing machinery, interrupt support and the admitted RT region depend on it. It is already spoken for. Treat only an explicitly negotiated common region according to its specific contract. There is no general extra application heap in the top page.

The home image supplies backing even where a zone may later appear. Permanent code and data occupy addresses outside the declared zones. A zone reserves a disjoint run in logical pages 1–6. Its position and width belong to the EXE layout. A CODE zone can show a callable segment. A DATA zone can show object storage. Several segments can share the same zone at different times, and separate zones may be active together. Plan these intervals before allocating an atlas, a decompressor or an event stack on the assumption that “there are still bytes free.”

### The arithmetic of an extent

An interval described by a base and byte count ends just *before* base plus count. Write capacity tests as two comparisons. First require the offset to be at most the logical size. Then compare the length with size minus offset. On SDCC Z80 an unsigned addition can wrap before a comparison sees it. A mathematical end at 10002h can otherwise look like a small successful extent. Use the width of the **offset**, not merely the width of the transfer count.

Keep separate accounts for the caller-addressable span, the object’s logical length, the allocation rounded to pages, and the request type’s maximum. A copied transfer may be smaller than all of these because a particular provider admits only a bounded descriptor. A returned 16-bit `int` must also represent the successful positive count. Splitting a transfer resolves the count problem only if every chunk has a valid pointer and the offset advances by actual progress.

### What must remain reachable

Entry, stack, low syscall staging and the code that restores a mapping all need stable addresses. Add the full reachable closure of an asynchronous handler: its helpers, lookup tables, literals and mutable state. A callback that calls a perfectly permanent function can still fail if that function consults a table hidden by the interrupted map. Inspect the map of the complete linked program. File scope, `static` and `const` describe properties of a C object. None by itself establishes visibility across a zone change.

The loader clears declared BSS. XMEM allocations have unspecified initial contents. A second run can expose state left by the first occupant of a page. Initialize live object data explicitly.
