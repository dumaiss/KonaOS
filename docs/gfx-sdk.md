# Graphics and image architecture

## A graphics session

A graphics application needs more than a way to put a pixel on the screen. It needs to decide what stays in video memory, when to submit a drawing operation, which parts of the screen to redraw, and when a new image becomes visible. A picture viewer and a text editor may use the same hardware while making very different decisions about all four. KonaOS places those decisions in the application and its libraries rather than in a permanent graphics subsystem in the nucleus.

The V9958 has its own video memory and a command engine. A program can ask that engine to fill or copy a rectangle while the CPU performs other work. It can also write packed image data directly through the video ports. The cost of invoking a kernel service for every drawing operation would obscure much of the advantage of those mechanisms. Instead, libgfx acquires the right to operate the device, then executes its rendering path in the application's address space.

The responsibilities are split between three parts: the driver owns the transition between users of VIDEO; the SDK owns the rendering machinery during a session; the application owns its presentation. An exclusive device handle is not a hardware-enforced barrier on a trusted Z80. It is a system-wide ownership agreement that allows the console and the graphics program to coexist without independently changing the same VDP registers.

## The VIDEO contract

The SDK negotiates VIDEO type/backend/version through IPC, then draws through reported direct ports. The driver retains ownership, guard, IRQ and hardware reset policy. There is no per-pixel or per-glyph IPC. CPU buffers/XMEM views and VRAM are different address spaces with different lifetime rules.

### From the console to an exclusive graphics session

A normal application can write text to a console without knowing the display hardware. The foreground terminal in libcon acquires a drawing row and uses this same backend. A graphics application needs a different arrangement because its rendering may depend on an uninterrupted sequence of VDP register, command and address operations.

```mermaid
flowchart LR
    Console["Foreground terminal yields VIDEO"] --> Acquire["Bind VIDEO exclusively and negotiate backend"]
    Acquire --> Session["Application and libgfx graphics session"]
    Session --> Ports["Direct ports"]
    Session --> Layout["Application VRAM layout"]
    Session --> Release["Unbind VIDEO / device release"]
    Release --> Restored["Blank hardware baseline"]
```

At acquisition the SDK binds the VIDEO publication and asks for its direct-access capabilities. It checks that it understands the backend before using the returned ports. This is the point at which the kernel and provider participate in the session. A fill, a text string or an image upload does not subsequently make an IPC request for each unit of drawing. The backend translates those operations into hardware commands and port sequences itself.

A destructive release resets hardware and advances the display generation. The parent draws a fresh prompt from application state. A healthy cooperating terminal instead quiesces commands, hides transient sprites and yields its drawing channel while the lifetime guard protects the bitmap. See [drawing and preservation](devices.md#drawing-and-preservation).

### Switching between a TUI and graphics

The local terminal already owns exclusive VIDEO. Keep a separately opened graphics session and a terminal session disjoint. A graphics-only child can simply open libgfx without entering the invited terminal. Finish transfers, flush and close graphics before returning. An application that owns a root terminal can shut down its TUI, close presentation, run graphics and then start a fresh terminal and redraw. A participating child that has replied must return to its publisher.

For mixed foreground text and a small logo, use `console_bitmap` between text calls. It flushes the pending batch first and writes an aligned packed row of up to 128 bytes. The local G6 layout uses the lower 64 KiB as a circular 512 by 256 bitmap with 85 by 26 visible 6 by 8 cells. Four display lines precede the text origin. The upper 64 KiB contains sprite colours at 1F000h, attributes at 1F200h and patterns at 1F800h. Slot zero is the cursor and slot one is an optional pointer controlled by `console_pointer`. The pointer is transient and remains independent of mouse input.

### The portability boundary

The API describes operations such as rectangle fill, copy, line and text rather than using the V9958's command mnemonics as its public vocabulary. This allows the backend to choose the most suitable implementation for an operation. It also prevents the application from having to repeat register-level code every time it draws.

That abstraction does not make every graphics mode or asset portable to every conceivable device. Capabilities, pixel packing and video-memory geometry remain significant. A program that uses a mode-specific encoded image or reserves particular VRAM scanlines depends on those properties. A backend with different hardware would have to implement the SDK contract and report compatible capabilities; applications would still need to respect the modes they actually use.

## Rendering components

The session and mode code keeps the exclusive handle and screen dimensions. The V9958 assembly implements port sequences and commands; font and atlas code prepares text; pointer code manages sprite tables; and upload code tracks the CPU VRAM address. Host tools prepare KIMG, KIMGLZ and font assets. The application chooses how these parts share VRAM and when to present the result.

The components cooperate around a single graphics session:

```mermaid
flowchart TB
    App["Application: presentation, layout, redraw and resource lifetimes"] --> Library
    subgraph Library["libgfx"]
        State["Session and mode state"] --- Drawing["Drawing primitives"]
        Drawing --- Queue["Command queue"]
        Drawing --- Assets["Font, atlas and pointer"]
        State --- Upload["Image upload"]
    end
    Library --> Backend["V9958 backend: registers, command engine and CPU VRAM writes"]
    Backend --> VRAM["VRAM"]
    Artwork["Host artwork"] --> Encoder["KIMG encoder"]
    Encoder --> Storage["File / KRES / XMEM"]
    Storage --> Upload
```

A font atlas, for example, belongs to the text subsystem but uses the same video memory as application images and the same command engine as rectangle operations. A pointer update also writes hardware state. Even though each component has a separate responsibility, the application must give them compatible allocations and arrange operations so that no subsystem steals the VRAM address from another in mid-transfer.

## Modes, commands and image sources

Supported modes are 512×212 with 16 palette colours, 256×212 with 256 colours, host-encoded YJK, and YJK+YAE. Exact mode enum/capabilities and drawing restrictions are in [gfx.h](../user/sdk/include/kos/gfx.h).

Primitive operations include fill/copy/line/shapes, logical operations, text, palette, pages and pointer support. `gfx_begin/end/flush` manage queued commands; submitting a command and waiting for engine completion are distinct. `gfx_wait` does not submit pending records; callers flush queued work before relying on its completion. Page selection, vblank wait and display enable are separate operations.

[KIMG](../user/sdk/include/kos/kimg.h) is a 16-byte header (`KIMG`, version/mode/flags/palette count, width/height, 32-bit payload size), RGB palette triples, then packed pixels. The header defines the byte offsets, and [the encoder](../tools/kimg.py) converts images on the host. The KIMGLZ upload decoder expects valid compressed input; it does not check every source and destination bound.

### Choosing a pixel representation

The four modes represent two different choices: how many logical pixels fit on a line and how a pixel's colour is encoded. The 512-column palette mode (GRAPHIC 6) stores two four-bit pixels per byte. It suits interfaces that need horizontal text and widget resolution. The 256-column modes use one byte per pixel and offer different colour representations. The ordinary indexed/direct-colour drawing path should not be confused with YJK, where colour information is distributed among neighbouring pixel bytes.

| Mode | Packed bytes per full row | Useful for | Rendering constraints |
|---|---:|---|---|
| 512×212, 16 palette colours | 256 | Text, editors, tracker and graphical interface chrome | Two pixels per byte; drawing colours are palette indices 0–15, with operation-specific alignment requirements. |
| 256×212, 256 colours | 256 | Pictures and ordinary byte-sized pixel drawing | One byte per pixel; no programmable 16-colour palette. |
| 256×212, YJK | 256 | Host-prepared artwork | Four pixels share chroma; fills require aligned COPY, and general line/text drawing is unavailable. |
| 256×212, YJK+YAE | 256 | Artwork with palette-colour text, menus and graphics | Palette overlays must preserve shared chroma bits; use the YAE-aware drawing paths described below. |

All four have the same full-width row byte count despite their different horizontal resolutions. The uncompressed visible payload of a full 212-line screen is therefore 256 × 212 = 54,272 bytes, before a KIMG header or palette. A program can stream that payload instead of attempting to keep a full-screen image in ordinary primary memory alongside its own code and stack.

### YJK+YAE: drawing over a shared chroma representation

YJK encodes luminance and chroma differently from an ordinary indexed bitmap. Four adjacent bytes contribute to a shared J/K chroma pair. YAE adds an attribute bit that allows individual pixels to display one of sixteen palette colours rather than their YJK colour. It is especially useful when an application wants a richly coloured picture with a crisp, limited-palette user interface over it.

The important detail is that the attribute does not remove the byte from its four-pixel chroma group. In YJK+YAE each byte has this structure:

```mermaid
flowchart TB
    subgraph Byte["YJK+YAE byte"]
        direction LR
        High["Bits 7–4: Y or palette"] ~~~ Attribute["Bit 3: A attribute"] ~~~ Low["Bits 2–0: J/K share"]
    end
    Attribute -->|A = 0| Luminance["Upper nibble encodes luminance: Y = nibble × 2"]
    Attribute -->|A = 1| Palette["Upper nibble selects palette entry"]
    Low --> Chroma["Contributes to shared group chroma in both cases"]
```

All bytes at x coordinates in the same group, starting at a multiple of four, contribute their lower bits to the shared chroma. Even if the second pixel is displayed as a palette colour, changing its lower three bits may change the colour of the first, third or fourth pixel when those are still YJK pixels.

Suppose a picture occupies a four-pixel group and a menu border must replace only pixel 1:

```mermaid
flowchart TB
    subgraph Before["Before: four-pixel group"]
        direction LR
        B0["YJK pixel 0: low bits j0"] ~~~ B1["YJK pixel 1: low bits j1"] ~~~ B2["YJK pixel 2: low bits k0"] ~~~ B3["YJK pixel 3: low bits k1"]
    end
    subgraph After["After: palette overlay at pixel 1"]
        direction LR
        A0["YJK pixel 0: low bits j0"] ~~~ A1["Palette pixel 1: low bits j1"] ~~~ A2["YJK pixel 2: low bits k0"] ~~~ A3["YJK pixel 3: low bits k1"]
    end
    Before -->|Change pixel 1 while preserving every chroma share| After
```

The names j0, j1, k0 and k1 here merely illustrate the four contributions; they are not a wire-format ordering specification. The correct change is to replace the attribute and palette/luminance bits of the chosen byte while preserving its low bits. Replacing the entire byte with a literal palette value would corrupt chroma for the group.

This yields two rendering cases. A fill covering a complete group can replace all four bytes, since none of the original YJK pixels in that group remains visible. A fill or shape covering only part of a group must preserve the lower three bits. The backend can express the latter as a logical AND with `07h` followed by a logical OR with `(palette_index << 4) | 08h`. In contrast, an XOR operation on the upper colour bits can leave the shared contributions unchanged. A whole-group copy or upload moves all four chroma contributions together, which is why source and destination alignment matter for YJK image rectangles.

Text introduces the same issue at glyph boundaries. The ink and background of an opaque string may cover part of a group at its two ends. Widening the rendered cell to group boundaries allows a whole-byte rendering path where appropriate, but an exact cell update must instead preserve the chroma contributions at those edges. Transparent text has a more demanding constraint: the background pixels are not to be modified at all. A mask atlas can retain the low bits for an ink pixel and leave the untouched background intact; a second colour atlas sets the palette and attribute bits without overwriting the group's chroma. Two logical copies realize that composition. This is why a YAE transparent text atlas needs room for both mask and colour material.

The same rule applies when saving the screen behind a popup. If a menu occupies x=11 through x=30, its saved-under region should cover x=8 through x=31 so that the backing copy consists of complete four-pixel groups. Restore that aligned region when dismissing the menu. The additional pixels in the saved area are not necessarily part of the menu; they ensure the colour representation can be restored as a unit. Ordinary arbitrary byte copies of only the menu's exact horizontal extent are not equivalent.

In pure YJK, a pixel is not independently selectable from the palette in this way. Choose YAE when drawing a palette interface over a picture. Keep the source artwork in host-encoded form; libgfx is a drawing library, not a general RGB-to-YJK converter. Mode-specific operation restrictions remain in the API contract.

## Drawing state and VRAM layout

The singleton graphics state retains mode metadata across close/reopen. Set a mode after every successful `gfx_open`; reopening the session does not initialize the hardware mode. The RAM font is process-owned; text fonts include 6×8 and 4×6 variants. An atlas uses spare VRAM scanlines, shared colour slots and per-glyph cell tables.

Two visible pages use 256-line spacing within VRAM where the mode supports them. Atlas bands, pointer tables and application images must not overlap. The pointer's deferred table/address updates cannot interfere with an active upload stream. YJK is host-encoded; operations that assume indexed pixels have mode restrictions rather than arbitrary RGB conversion.

### Layout is a graphics-memory resource

VRAM is not an extension of the CPU's primary heap. The processor reaches it using VDP operations, and an XMEM handle cannot name a region of VRAM. Conversely, a video coordinate is not an ordinary C pointer. The SDK makes use of this distinction by letting the hardware copy pixels between regions without first transferring them to the Z80.

A typical two-page arrangement uses the first 212 lines of each 256-line page for visible content and the remaining lines for working storage. The second page can hold a frame under construction while the first remains visible. Spare regions may contain glyph atlases, application assets or pointer tables, but only if the allocations do not overlap.

```mermaid
flowchart TB
    subgraph VRAM["VRAM rows: two 256-line pages"]
        P0["Rows 0–211: page 0 visible image"]
        Spare0["Rows 212–255: spare / application or atlas"]
        P1["Rows 256–467: page 1 visible image"]
        Spare1["Rows 468–511: spare / application or atlas
Reserve pointer tables here when used"]
        P0 ~~~ Spare0 ~~~ P1 ~~~ Spare1
    end
    classDef address text-align:left;
    class P0,Spare0,P1,Spare1 address;
```

The active screen and hidden screen have separate content, but the command engine and CPU VRAM address machinery are shared. The application needs to coordinate both the spatial allocation (which rectangles belong to which purpose) and the temporal allocation (which operation currently controls the address/command sequence). Changing display mode changes the interpretation of coordinates and can invalidate the arrangement. Reestablish it when setting a mode, rather than assuming the preceding session's configuration is still suitable.

### Text: expansion versus copying

A bitmap font is compact in CPU memory: each glyph is represented by rows of foreground/background bits. To render opaque text, the backend expands those bits to the packed pixel representation of the selected mode and writes the resulting pixels. This is useful when the text cell is intended to replace the background.

Transparent text instead needs to preserve arbitrary artwork behind the glyph. The off-screen atlas approach builds glyph cells in video memory and uses the command engine to copy only the ink pixels. It trades off-screen storage and initial glyph preparation for reuse. Colour-specific atlas material and glyph ranges are important because the cached pixels are already encoded for a particular font, mode and colour. The application supplies a band sufficiently large for the required atlas; it should not let an image upload subsequently overwrite that band. The YAE mask/colour case described above needs additional space because it cannot use a simple transparent copy of an ordinary indexed glyph.

For an application with a frequent status display, opaque text on a known background may be the simpler choice. For captions over changing artwork or text on a patterned background, an atlas avoids reconstructing the background every time a glyph is drawn. These are rendering policy choices rather than new console or nucleus services.

## Open, draw, upload and close

`gfx_open` binds `/dev/video` exclusively, checks the device type and direct-access information, and sets up ports and font state before making the session available. Mode selection waits for the VDP, configures it and resets drawing state. The application chooses when to show the result. Close waits for submitted work when the mode state calls for it, attempts to release VIDEO, then discards queued commands and clears the session. It ignores release errors.

Batching retains command records until submission. Assembly serializes VDP register/address sequences with the documented IFF behavior and waits where command/address ownership requires it. Text can use opaque glyph expansion or a transparent atlas, with YJK+YAE mask/colour-slot requirements.

Beginning an upload checks geometry and pixel packing, attempts to flush queued drawing, and starts the single upload stream. It ignores the flush result. Writes accept complete chunks, splitting them across rows and updating the VRAM address as needed. Ending an incomplete upload clears the active stream and returns an error; pixels already written stay in VRAM.

An XMEM upload uses an application-owned object, zone and reusable prepared view. It prepares each range without mapping it, opens the view for the upload, then attempts to close it before reuse. Close and release the view before freeing the object. For LZ uploads, provide separate source and output buffers with enough space, a properly terminated stream and valid references to previously decoded bytes.

### The three stages of drawing

Batching does not mean the VDP runs several commands simultaneously. It allows the SDK to collect command descriptions and submit them in order through the backend. Before the next hardware command can use the engine, the previous one must have reached the appropriate completion state. After the last command is submitted, the CPU need not always wait for it before returning to other work.

```mermaid
sequenceDiagram
    participant CPU as Application / SDK
    participant Queue as Software command queue
    participant VDP as VDP command engine
    CPU->>Queue: Build A
    CPU->>Queue: Build B (queue now A, B)
    CPU->>Queue: Flush
    Queue->>VDP: Issue A
    VDP->>VDP: Execute A
    VDP-->>Queue: A complete, engine ready
    Queue->>VDP: Issue B (queue drained)
    Note over CPU,VDP: CPU may do other work while B executes
    VDP->>VDP: Execute B to completion
    Note over CPU,VDP: Display continues using the currently selected page
```

There are consequently three different milestones: a primitive has been accepted into the software queue; the primitive has been submitted and completed by the device; and the page containing the result has become visible. Confusing those stages is a common way to get incomplete frames. A wait on the command engine cannot submit a record that is still in the software queue. Flush first, then wait if the next operation depends on completed pixels. Presentation is a separate choice, as is synchronization with vertical blank.

The software queue is valuable when an application is composing a number of drawing operations, but it is not a place to put the bytes of a full image. Large CPU-to-VRAM transfers use the streaming path instead.

### An upload is a continuing operation

An upload begins by establishing rectangle geometry and a position in the packed stream. Each subsequent write consumes bytes from that stream. A caller can read an image in bounded chunks without allocating the entire rectangle in conventional memory. The upload machinery advances across rows and programs the video address as needed, with a simpler continuous case for a full-width rectangle.

```mermaid
flowchart LR
    File["File or KRES entry"] --> Buffer["Bounded CPU buffer"]
    Buffer --> Write["Upload write"]
    Object["XMEM object"] --> View["Prepare and open DATA view"]
    View --> Write
    Pixels["Generated packed pixels"] --> Write
    Write --> VRAM["VRAM"]
    Write -.->|After consuming a mapped span| Close["Close view before reuse"]
```

The bytes are already in the destination mode's representation. If the mode packs two pixels per byte, the caller supplies packed bytes, not one byte for each logical pixel. If the destination is YJK/YAE, the source must preserve the complete group representation and the rectangle alignment rules.

XMEM avoids an intermediate buffer when the object can be displayed through an appropriate DATA zone. Prepare the view, open it around the portion being consumed, and close it before reusing its logical addresses. For a large object, the usable span returned by view preparation determines how far the upload can advance on that mapping. The SDK's reusable prepared view can reduce repeated setup but does not extend the lifetime of a pointer after the view is closed. The object remains owned by the caller, and view retirement must precede releasing it.

Compressed KIMGLZ material uses a different path: decode a trusted block into suitable separate CPU storage, then send the unpacked representation to the same streaming interface. Compression is an asset-delivery choice, not a different graphics mode. The host does the expensive conversion of artwork and palette into bytes. The application does not need to implement a desktop-format PNG or JPEG decoder merely to display a prepared picture.

During the upload, another operation that independently programs the CPU VRAM address can destroy the stream's state. Complete or cancel the upload before proceeding with such operations. Incomplete output is a partially drawn rectangle, not an atomic transaction. If it must never be shown, target an off-screen region and present it only after completion.

### Presenting one image without showing a partial upload

Bind VIDEO with `gfx_open`, check acquisition and call `gfx_set_mode` for this session. Choose the destination page and reserve any atlas or pointer bands before setting the VRAM write address. Read the KIMG palette and geometry, then feed complete packed pixel chunks that fit both the source span and the upload's remaining count. An upload can span many XMEM views. Finish using the current pointer before replacing the view.

Keep the display on the existing page until the image has arrived. If drawing commands add a caption, flush their queue before waiting for hardware completion. Then select the display page, synchronizing with vertical blank as required. A failure half-way through upload requires a redraw or discarding the partially filled page. Merely closing the upload cannot retract bytes in VRAM.

For interactive drawing, track the mouse in logical screen coordinates and convert to mode coordinates before clipping the brush rectangle. In a switch from 512 to 256 columns, a point halfway across the screen moves from x=256 to x=128. Mode setup also changes offscreen allocations. Reestablish the pointer before displaying it in the new mode.

### A pointer over light and dark surfaces

Use `gfx_pointer_shape` for a single mask or `gfx_pointer_shape2` for separate outline and fill masks. See [the pointer contracts](../user/sdk/include/kos/gfx.h) for the byte layout and validation. Use distinct nonzero sprite colours for two planes. In the 512-wide mode the two planes can use palette indices 15 and 3 with [the UI palette](ui-sdk.md). The pointer itself never establishes a palette.

Keep the last 16 rows of page one free from the first successful installation through mode reset or release. A shape change copies its bytes, so a caller may reuse its buffer immediately. A streaming upload defers both installation and motion. Finish or cancel the stream and call `gfx_pointer_show` again with the latest position, even if the coordinates did not change. Hide keeps the reservation. After a mode change, show reinstalls the retained shape. A terminal uses its own sprite layout under its separate drawing lease.

### Showing the page from another line

`gfx_set_origin` selects the first line of the display. The page wraps around after line 255, and a pointer shown by libGFX keeps its place on the display. All drawing still counts from line 0 of the page, so a rectangle across line 255 has to be split. A mode set returns to line 0. KView uses this for [text programs below its menu bar](devices.md#text-programs-below-the-menu-bar), where the terminal scrolls by moving the origin.

## Port and buffer ownership

Keep the exclusive VIDEO handle open, select a mode, and keep the graphics code, data and stack mapped while using the library. Its shared state supports one operation at a time. During an upload, avoid drawing or other CPU VRAM accesses that would change the upload address. The ownership mechanism relies on programs cooperating; it cannot stop unrelated code from writing the same ports.

Keep packed row-bytes × height within the supported count range: the assembly remaining count is modulo 65536, even for geometrically valid rectangles. Signed count results at least 32768 can look negative without being errno. Atlas `first+count` and `y+lines` checks narrow to 16 bits; check for overflow before passing an atlas table or band.

## Partial drawing and release

A drawing or upload error can leave pixels already written to VRAM. An oversized chunk is rejected before that chunk is written, but earlier chunks remain. A null data pointer is accepted only with zero length; even then, the full-width path can program the VDP and wait for it. Ending the upload does not undo pixels.

The XMEM upload helpers ignore `vclose`/`vfree` errors. A failed release can leave a prepared id behind, and reusing that descriptor can lead to an out-of-range view calculation. Keep control of the descriptor and its closed/open state while using these helpers. The LZ decoder expects valid input and sufficient output space; it does not check every offset or reference to earlier decoded bytes. Atlas arithmetic can also wrap past range checks and overrun the cell tables, so check dimensions and counts before calling it.

## Rendering budgets

Command batching amortizes setup; direct port access avoids repeated IPC. Text atlases consume spare scanlines and need explicit allocation against pointer/image use. The queue and table sizes, pixel pitch and upload count width set practical limits. Measure frame time, command latency and stack use with the modes and drawing workload your application uses.

## Implementation locator

| Source | Responsibility |
|---|---|
| [Lifecycle](../user/sdk/gfx/src/gfx.c), [mode](../user/sdk/gfx/src/gfx_mode.c) | Session and presentation state |
| [Backend](../user/sdk/gfx/src/backends/v9958/v9958_gfx.c), [commands](../user/sdk/gfx/src/backends/v9958/gfx_cmd.asm) | VDP capability/queue and command execution |
| [Atlas](../user/sdk/gfx/src/gfx_atlas.c), [text](../user/sdk/gfx/src/backends/v9958/gfx_text.asm) | Glyph geometry and rendering |
| [Pointer](../user/sdk/gfx/src/gfx_pointer.c) | Sprite/table ownership |
| [Upload](../user/sdk/gfx/src/backends/v9958/gfx_upload.asm), [XMEM upload](../user/sdk/gfx/src/gfx_upload_xmem.c), [LZ](../user/sdk/gfx/src/backends/v9958/gfx_upload_lz.asm) | Stream and borrowed mappings |
| [KIMG encoder](../tools/kimg.py), [LZ tool](../tools/kimglz.py) | Host asset encoding |

## Further reading

[SDK](sdk.md) · [Devices](devices.md) · [XMEM](memory.md) · [KRES](kres-sdk.md) · [TUI](tui-sdk.md) · [SN-Track display](sntrack-ui.md)
