# VR4300 interpreter status

`source/cpu.c` is the initial portable interpreter layer for the N64 VR4300. It establishes the 64-bit GPR/HI/LO state, delay-slot branch sequencing, basic CP0 state and exception vectors, integer ALU operations, multiply/divide, loads/stores, LL/SC, and a one-instruction device-clock handoff to the machine scheduler.

This is deliberately an initial CPU execution layer, not a claim of VR4300 completeness. The interpreter now has a 32-entry paired-page TLB, ASID/global matching, valid/dirty checks, direct KSEG0/KSEG1 mapping, TLBR/TLBWI/TLBWR/TLBP, Count/Compare timing, 64-bit branch and trap predicates, LDL/LDR/SDL/SDR, and LL/SC reservation versioning for CPU stores and RCP DMA writes. WAIT now suspends instruction retirement while machine/RSP clocks continue, and wakes on an enabled interrupt before fetching the next instruction. Remaining CPU work includes cache semantics, precise FPU exception flags, full CP0 edge cases, and broader instruction conformance. COP1 includes single/double arithmetic, square root, sign operations, rounding/conversion to integer formats, and condition-code comparisons; single-precision arithmetic now stays in the single-precision path to avoid double-rounding. The reset vector still requires the PIF/boot-ROM or equivalent validated HLE boot path before a cartridge can start. The frontend invokes the HLE boot path and runs the interpreter after a ROM is loaded. RSP scheduling, RDP/NVK command execution, AI audio output, and VI half-line timing are connected in source but not yet build- or hardware-validated.

The COP1X execution path now includes fused MADD/MSUB/NMADD/NMSUB single- and double-precision operations and treats PREFX as a non-faulting prefetch hint. A directed host regression covers fused single/double arithmetic and PREFX decode.

The implementation is a native C adaptation, not a wholesale import of ares's framework-dependent CPU classes. It must be validated against a MIPS/VR4300 instruction test suite before it is used as the basis for game boot.


## Recent ISA corrections

The interpreter now decodes the MIPS III 64-bit multiply/divide operations as SPECIAL functions (DMULT, DMULTU, DDIV, DDIVU), distinguishes trapping DADD/DSUB from non-trapping DADDU/DSUBU, and implements LLD reservation setup. The R4300 SPECIAL2 opcode space is treated as reserved rather than being populated with non-R4300 operations. These changes have regression cases in the host test suite; the suite has not yet been executed.


## Branch displacement and LL/SC bookkeeping

Branch target calculation uses signed multiplication rather than left-shifting negative immediates. BEQ/BNE and likely variants compare full 64-bit GPR values. LL/SC reservations use the translated physical address and a 16-byte RDRAM write-version granule; CPU stores and PI/SI/SP DMA writes invalidate the affected reservation. Exception entry and every SC attempt clear the reservation. GPU-side RDP write coherence still needs validation.


The variable 64-bit shift instructions (DSLLV, DSRLV, DSRAV) are decoded, and signed 32-bit DIV handles the INT32_MIN / -1 corner without invoking C signed-division overflow. LDL/LDR and SDL/SDR now implement the big-endian 64-bit merge semantics. Trap comparisons use the full 64-bit operands, including the REGIMM immediate trap forms. Count advances once per two CPU cycles and raises the Compare timer interrupt at equality. Regression cases were added; they remain unexecuted pending the batched host validation milestone.


ERET now distinguishes Error Level (Status.ERL) from Exception Level (Status.EXL): ERL returns through ErrorEPC and clears ERL; otherwise it returns through EPC and clears EXL. It also clears pending branch-delay bookkeeping. A regression case covers both return paths.
