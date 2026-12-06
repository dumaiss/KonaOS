# start | Audience and authority

This book is for the programmer bringing an application to a Zephyr-80. You should be able to write a small C program, follow a pointer and read a hexadecimal address. You can build the first executable with the host tools alone. To watch it run, you will need a board running KonaOS or a Zephyr-80 emulator with a matching image.

### At the program boundary

There is a moment when a pointer still holds 4000h, the bytes it once addressed are still in RAM, and reading through it has become a mistake. The operation in between was a change of view. Much of this manual concerns facts like that one. Which bytes are visible? Who owns the file cursor? Has the display engine finished, or has the library simply accepted another command?

The early chapters answer those questions for an ordinary executable. Later chapters follow the same questions into device sessions, drawing libraries and time-sensitive playback. A little Z80 knowledge helps with a link map or a debugger. The C examples use the public SDK, so assembly can wait until an address, register or timing boundary calls for it.

### Which edition to trust

This edition describes SDK 0.2.0, ABI 3 and KEX2 format 4 for board 1. Check the kit’s `VERSION` file, keep the link map alongside its EXE and use the system image that will run it. For a C call, consult the declaration and contract shipped in that kit. For bytes at the system boundary, consult the matching ABI and executable-format definitions. Which devices are present and how long a transfer takes also depend on the installed system. [Appendix A](#app-a) identifies the conditions behind its timing figures.

This Manual explains how the parts fit together. Keep the separate [KonaOS SDK Reference](../KonaOS-SDK-Reference/index.html) at hand for individual calls. For a sustained project, the companion [KonaOS Developer’s Workshop](../KonaOS-Developers-Workshop/index.html) takes programs from source to running code. The [reading paths](#reading-paths) are for occasions when you already know what you want to build.

# reading-paths | Reading paths

If this is your first Zephyr-80 program, read [What you are writing (1)](#ch1) and work through [Your first hour with KonaOS (2)](#ch2). After that, follow the row that describes the work on your desk. The numbers are chapters and the letters are appendices.

| Your program or problem | Read in this order |
| --- | --- |
| A shell utility with options | [Arguments and exit (3)](#ch3), then [console and decoded keys (9)](#ch9). Start the option loop at the first supplied word. |
| A file converter or cataloguer | [Paths and bindings (6)](#ch6), [file and stream I/O (7)](#ch7), then [readers and buffering (11)](#ch11). Decide how to handle a short final record. |
| Code or tables that have outgrown the permanent image | [The working map (4)](#ch4), [placement rules (5)](#ch5), [objects and segments (8)](#ch8), then [EXE geometry (C)](#app-c). Mark what must be visible at the same time. |
| Input or work on a clock | [Device ownership (9)](#ch9) and [event delivery (10)](#ch10). Decide what the callback can record for the foreground. |
| A full-screen text editor | [Text surfaces and widgets (12)](#ch12), then [application designs (16)](#ch16). Keep the editable document apart from the cells that display it. |
| Pictures, graphics or a mouse-driven interface | [Bitmap graphics (13)](#ch13) and [the two-resolution pointer example (16)](#ch16). Track which page you draw and which page the user sees. |
| A music or sample player | [Events (10)](#ch10), [refill budgets (11)](#ch11), then [sound and sampled audio (15)](#ch15). Budget the longest foreground pause. |
| A game or editor with many assets | [Resource containers (14)](#ch14), then [file and handle limits (18)](#ch18). Plan which backing files must remain open. |
| A transfer that misses its deadline | [Crossing and transfer costs (A)](#app-a), then [measurement and planning (11)](#ch11). Compare buffer location and cache state before changing chunk size. |
| A binary or call that fails | For a packer refusal, use [EXE geometry (C)](#app-c). For a launch or runtime failure, use [running the EXE (17)](#ch17), [fault diagnosis (18)](#ch18) and [status codes (B)](#app-b). |

Assembly callers can go directly from [process entry (3)](#ch3) to [the assembly boundary (D)](#app-d). The [subject index (E)](#app-e) locates topics that span several chapters.
