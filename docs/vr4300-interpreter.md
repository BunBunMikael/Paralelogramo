# VR4300 interpreter status

`source/cpu.c` is the initial portable interpreter layer for the N64 VR4300. It establishes the 64-bit GPR/HI/LO state, delay-slot branch sequencing, basic CP0 state and exception vectors, integer ALU operations, multiply/divide, loads/stores, LL/SC, and a one-instruction device-clock handoff to the machine scheduler.

This is deliberately an initial CPU execution layer, not a claim of VR4300 completeness. The interpreter now has a 32-entry paired-page TLB, ASID/global matching, valid/dirty checks, direct KSEG0/KSEG1 mapping, and the TLBR/TLBWI/TLBWR/TLBP CP0 operations. Remaining CPU work includes cache behavior, unaligned 64-bit and edge-case load/store semantics, complete unaligned load/store semantics, full CP0/interrupt timing, precise FPU exception flags and traps, and precise exception/delay-slot state. COP1 now includes single/double arithmetic, square root, sign operations, rounding/conversion to integer formats, and condition-code comparisons; its regression coverage is in the host suite. The reset vector still requires the PIF/boot-ROM or equivalent validated HLE boot path before a cartridge can start. The frontend now invokes the HLE boot path and runs the interpreter after a ROM is loaded. This is an execution milestone only: RSP/RDP scheduling, audio, and VI scanout are not yet connected.

The implementation is a native C adaptation, not a wholesale import of ares's framework-dependent CPU classes. It must be validated against a MIPS/VR4300 instruction test suite before it is used as the basis for game boot.


## Recent ISA corrections

The interpreter now decodes the MIPS III 64-bit multiply/divide operations as SPECIAL functions (DMULT, DMULTU, DDIV, DDIVU), distinguishes trapping DADD/DSUB from non-trapping DADDU/DSUBU, and implements LLD reservation setup. The R4300 SPECIAL2 opcode space is treated as reserved rather than being populated with non-R4300 operations. These changes have regression cases in the host test suite; the suite has not yet been executed.


## Branch displacement and LL/SC bookkeeping

Branch target calculation now avoids left-shifting negative signed immediates, which is undefined behavior in C. LL/SC reservations are tracked against the exact effective address rather than an 8-byte-masked address, and exception entry clears the reservation. This is a conservative interpreter-level correction; reservation invalidation by all intervening bus writes and the exact hardware reservation granule still require a full coherence audit.


The variable 64-bit shift instructions (DSLLV, DSRLV, DSRAV) are now decoded, and signed 32-bit DIV handles the INT32_MIN / -1 corner without invoking C signed-division overflow. Regression cases were added; they remain unexecuted pending the batched host validation milestone.


ERET now distinguishes Error Level (Status.ERL) from Exception Level (Status.EXL): ERL returns through ErrorEPC and clears ERL; otherwise it returns through EPC and clears EXL. It also clears pending branch-delay bookkeeping. A regression case covers both return paths.
