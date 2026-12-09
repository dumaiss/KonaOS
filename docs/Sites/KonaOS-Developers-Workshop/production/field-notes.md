# A | Bench reference

### Which number did you just receive?

| Value | Meaning at this boundary | Preserve it as |
| --- | --- | --- |
| A nonnegative file binding | A row owned by this process and associated with a provider object | The handle type accepted by its SDK wrapper |
| A positive XMEM allocation result | A process-owned object identity | The complete object handle plus a logical length |
| An open view’s pointer | A span in the currently displayed mapping | A temporary pointer paired with its returned length |
| A resource offset | A byte relative to the beginning of one named resource | A checked 32-bit offset into its logical extent |
| A raw read result | Negative error, zero end, or positive byte count | A signed result until the error test is complete |
| A buffered item count | Number of complete items transferred | Item count paired with stream error and EOF state |
| A child result at the EXEC gate | The child’s 16-bit status with carry clear | Status interpreted according to the child’s contract |

### A packed example, decoded

In the edition build of WINDOW, the header is 40 bytes and the primary payload is 5,707 bytes. A 16-byte segment record follows at file offset 5747. One alignment byte follows the record. Its 38-byte CODE payload starts at file offset 5764 and ends at the 5802-byte file boundary. In memory that CODE starts at 8000h. Seeking to file offset 8000h would take you past the end of the EXE. Its entry offset is 93 decimal, which becomes logical 015Dh after adding the 0100h load base.

The first two encoded zone bytes are 4Ah and 8Ch. For 4Ah the low three bits give first page 2, the next three bits give count 1, and use 1 denotes DATA. For 8Ch these fields are 4, 1 and 2, giving a CODE zone at page 4. The other two bytes are zero. The packer checks these intervals against the permanent stack, entry and one another. The recorded page budget for segments is separate from the seven primary pages supplied to the process.

| Build choice | Use it for | Inspect afterwards |
| --- | --- | --- |
| STACK and STACK_TOP | Reserve the downward-growing stack and its exclusive upper limit | Every byte of the reservation is permanent, including space for deepest calls and delivered events |
| HEADROOM | Keep slack when placing permanent code and data | Reported room in each usable run |
| ZONES and OVERLAYS | Specify logical runs and the named CODE segments that use them | Generated zone constants, assigned link bases and return paths |
| DATASEGS and BLOBS | Supply bound tables and unbound payloads | Segment kind, object ownership and view extent |
| PLACE, PERMANENT and PRIVATE | Pin modules, preserve reachable handlers or localize segment state | Closure, pointer-member edges and unexpected cross-segment references |

### Limits at a glance

| Resource | Edition limit | Consequence |
| --- | --- | --- |
| Startup tail | 125 raw bytes | Keep help text in the program. Pass paths to larger inputs. |
| Canonical path | 127 bytes excluding terminator | Budget the CWD prefix when accepting a relative name. |
| One IPC descriptor | 4096 bytes | Split larger requests and advance by actual progress. |
| Prepared views / activations | 16 / 16 | A closed prepared view still uses a slot until released. |
| Runtime XMEM | Up to 56 KiB in byte mode or 16 pages in page-unit mode | Check free SRAM, object slots and your own logical extent. |
| EXE segments | 8 rows, 128 rounded segment pages in the format | Available runtime backing can be smaller. |
| Open stdio / IOC-FAT files | 4 per process / 2 across the provider | One pack can carry multiple logical resources. |
| Low syscall argument area | 0100h–1FFFh inclusive | The complete record has to fit. |
| Ordinary caller buffer area | 0100h–DFFFh inclusive | Check the full mathematical extent before narrowing. |
| KRES records | 512 bytes, 8 catalog entries per record | Used length and reserved capacity are separate. |

### Decoding an error

The following are the ABI errno numbers in hexadecimal. A wrapper returning negative errno negates these values. A FILE pointer, a count, a void cleanup or a child’s exit status has its own return convention. Inspect the declaration when a numeric zero could mean either success or no progress.

@errors

### What to keep beside the machine

The workshop archive holds complete sources, the Makefile, the ascending-byte fixture, the CSM score, its compiled ZTR and the sealed pack. Run `make` in its extracted directory with `KOS_SDK_ROOT` set to build all seven EXEs. Each named Make target builds one. On an 8.3 card the EXE names fit as printed. The HTML edition includes the archive for offline use. Its SDK finder opens the exact declaration, header contract and associated types without a network connection.

For implementation work, the kit’s public headers and its include/abi tree fix the contracts used by this edition. In the KonaOS checkout, consult docs/abi.md for gate records and errno, docs/exe-format.md for packer geometry, and docs/memory.md for mapping and activation rules. docs/filesystem.md and docs/vfs.md document provider scope and short transfers. The matching gfx-sdk, tui-sdk, snd-sdk and kres-sdk chapters document library limits. The ZTR-Format and csm-language guides distinguish binary playback from score notation. Use the release-matched documents when updating an example for another system build.
