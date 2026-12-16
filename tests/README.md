# KonaOS test catalogue

| Test | Purpose | Prerequisites |
|---|---|---|
| [System residency runner](system_residency.py) | Build and verify mapped residency images by stage. | Run from the admitted KonaOS source root with an existing output directory outside that root. Each stage records its link inputs. |
| [Native system view link](residency_p3_c1.py), [target fixture](target/residency/p3_c1.asm) and [evidence controls](test_residency_p3_c1.py) | Validate ready-last bootstrap, fixed CODE/DATA mapping transitions, pinned/mutable lifetimes, object replacement, preserving copy, request and stack refusal, IRQ/NMI interleavings and unchanged application mappings. | SDCC, SDAS, SDLD, a C compiler for the maintained simulator and an absolute output directory outside the source root. |
| [Checked kernel placement](residency_p3_c2.py), [linked controls](test_kernelplace.py) and [target fixture](target/residency/p3_c2.asm) | Check declaration and exact relocation refusals, link-derived manager bindings, reset DAT establishment, working-to-system gate fetches, and native copy/IRQ/NMI behavior. | SDCC, SDAS, SDLD, a C compiler and the maintained simulator. The stage output directory must be outside source. |
| [Nucleus boot placement](residency_p3_c3.py) and [mapped entry](target/residency/p3_c3.asm) | Replay linked reset through pre-service preparation, the native manager, mapped service routes, ROMFS EXE launch and exit, and fixed/common stack and restoration checks. Validate the actual linked graph including copied child vectors, guarded VFS switch entries, and exact pending driver operands. | Same toolchain as the checked placement stage. Run stage `p3-c3` with separate build and verify actions. |
| [Driver composition](residency_p3_c4.py) and [timed invocation](target/residency/p3_c4.asm) | Build the ordinary packed ROM and replay its driver bindings through recovery installation, dispatch, mapping restoration, private stacks, IRQ/NMI and equivalent invocation timing. Check that incomplete graphs and mixed recovery contents refuse. | Run stage `p3-c4` with separate build and verify actions. |
| [Mapped service integration](residency_p3_c6.py) | Replay configured serial, production and acceptance images. Check optional driver backing, view, bulk extent and dependency admission, preserved store payloads and the shell's child-launch ownership. | Build the named images and provide the preserved application and resource files under the output directory. Run stage `p3-c6` with separate build and verify actions. |
| [Process fixture layout](test_process_fixture_layout.py) | Check the linked reset copy destinations and reject aliases, non-SRAM destinations and reserve mismatches. | Build the fixture with `make process_test` before running the host test. |
| [Integrated residency closure](residency_p3_c7.py) | Seal checked image generations, replay deliberately added nucleus and driver providers, and exercise ROMFS directory growth through native system-object management. Verify the ordinary service matrix and the matched invocation comparator. | Build normal acceptance images and run stage `p3-c7` with separate build and verify actions. |
| [Receipt controls](test_system_residency.py) | Refuse missing, modified or escaping artifacts and incomplete mandatory case sets. | Python 3 and the standard-library test runner. |

[Instruction timing](test_sim_timing.py) checks complete conditional branch,
call and return clocks, memory BIT timing and the mapped profiler's accounting
against the Z80 instruction specification. [Opcode fuzz](test_sim_trace.py)
pins register, mapping, memory and port behavior both with and without the
T-state counter, so a timing change can be checked independently. Build the
simulator with `make sim-core` before running these tests.
