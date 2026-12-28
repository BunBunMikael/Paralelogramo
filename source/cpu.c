#include "cpu.h"
#include "rsp.h"

#include <limits.h>
#include <float.h>
#include <math.h>
#include <string.h>

#define OP(i) ((i) >> 26)
#define RS(i) (((i) >> 21) & 31u)
#define RT(i) (((i) >> 16) & 31u)
#define RD(i) (((i) >> 11) & 31u)
#define SA(i) (((i) >> 6) & 31u)
#define FN(i) ((i) & 63u)
#define IMM(i) ((int16_t)((i) & 0xffffu))
#define UIMM(i) ((uint16_t)((i) & 0xffffu))

enum {
    CP0_INDEX = 0, CP0_RANDOM = 1, CP0_ENTRYLO0 = 2, CP0_ENTRYLO1 = 3,
    CP0_PAGEMASK = 5, CP0_WIRED = 6,
    CP0_CONTEXT = 4, CP0_BADVADDR = 8, CP0_COUNT = 9, CP0_ENTRYHI = 10,
    CP0_COMPARE = 11, CP0_STATUS = 12, CP0_CAUSE = 13,
    CP0_EPC = 14, CP0_PRID = 15, CP0_CONFIG = 16,
    CP0_LLADDR = 17, CP0_WATCHLO = 18, CP0_WATCHHI = 19,
    CP0_XCONTEXT = 20, CP0_ERROREPC = 30
};

static uint64_t sx32(uint32_t v) { return (uint64_t)(int64_t)(int32_t)v; }
static uint64_t sx16(uint16_t v) { return (uint64_t)(int64_t)(int16_t)v; }
static uint64_t sx8(uint8_t v) { return (uint64_t)(int64_t)(int8_t)v; }
static uint32_t normalize_tlb_page_mask(uint32_t value)
{
    /* PageMask encodes a pair of equal-sized pages. Only contiguous low
     * mask bits are implemented by the VR4300; reserved/discontiguous bits
     * read back as zero rather than creating malformed translation windows. */
    uint32_t bits = (value >> 13) & 0x0fffu;
    unsigned count = 0;
    while (count < 12u && (bits & (1u << count)))
        count++;
    return count ? (((1u << count) - 1u) << 13) : 0u;
}
static uint64_t branch_target(uint64_t pc, int64_t displacement) { return pc + (uint64_t)(displacement * 4); }

/* The R4300 exposes two FPR layouts selected by Status.FR. In FR=0,
 * single-precision registers are the low/high words of an even FPR pair,
 * while double-precision values occupy the even register pair. */
static bool fpu_fr(const N64Cpu *c) { return (c->cp0[CP0_STATUS] & (1ull << 26)) != 0; }
static uint32_t fpr_read32(const N64Cpu *c, unsigned index)
{
    if (fpu_fr(c)) return (uint32_t)c->fpr[index];
    uint64_t pair = c->fpr[index & ~1u];
    return (uint32_t)(pair >> ((index & 1u) ? 32u : 0u));
}
static void fpr_write32(N64Cpu *c, unsigned index, uint32_t value)
{
    if (fpu_fr(c)) {
        c->fpr[index] = (c->fpr[index] & 0xffffffff00000000ull) | value;
    } else {
        unsigned even = index & ~1u;
        unsigned shift = (index & 1u) ? 32u : 0u;
        uint64_t mask = 0xffffffffull << shift;
        c->fpr[even] = (c->fpr[even] & ~mask) | ((uint64_t)value << shift);
    }
}
static uint64_t fpr_read64(const N64Cpu *c, unsigned index)
{
    return c->fpr[fpu_fr(c) ? index : (index & ~1u)];
}
static void fpr_write64(N64Cpu *c, unsigned index, uint64_t value)
{
    c->fpr[fpu_fr(c) ? index : (index & ~1u)] = value;
}

static bool fpr_is_signaling_nan(const N64Cpu *c, unsigned index, bool is_double)
{
    if (is_double) {
        uint64_t bits = fpr_read64(c, index);
        return (bits & 0x7ff0000000000000ull) == 0x7ff0000000000000ull &&
               (bits & 0x000fffffffffffffull) != 0 &&
               (bits & 0x0008000000000000ull) == 0;
    }
    uint32_t bits = fpr_read32(c, index);
    return (bits & 0x7f800000u) == 0x7f800000u &&
           (bits & 0x007fffffu) != 0 &&
           (bits & 0x00400000u) == 0;
}

static float fpr_read_float(const N64Cpu *c, unsigned index)
{
    uint32_t bits = fpr_read32(c, index);
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static double fpr_read_double(const N64Cpu *c, unsigned index)
{
    uint64_t bits = fpr_read64(c, index);
    double value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static void fpr_write_float(N64Cpu *c, unsigned index, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    fpr_write32(c, index, bits);
}

static void fpr_write_double(N64Cpu *c, unsigned index, double value)
{
    uint64_t bits;
    memcpy(&bits, &value, sizeof(bits));
    fpr_write64(c, index, bits);
}

enum {
    FPU_EX_INEXACT   = 1u << 0,
    FPU_EX_UNDERFLOW = 1u << 1,
    FPU_EX_OVERFLOW  = 1u << 2,
    FPU_EX_DIVZERO   = 1u << 3,
    FPU_EX_INVALID   = 1u << 4
};

static long double fpu_round_mode(long double value, unsigned mode)
{
    switch (mode & 3u) {
    case 1: return truncl(value);
    case 2: return ceill(value);
    case 3: return floorl(value);
    default: {
        /* Round-to-nearest, ties-to-even, independent of the host thread's
         * floating-point environment. floor() also handles negative ties. */
        long double lower = floorl(value);
        long double fraction = value - lower;
        if (fraction < 0.5L) return lower;
        if (fraction > 0.5L) return lower + 1.0L;
        return fmodl(fabsl(lower), 2.0L) == 0.0L ? lower : lower + 1.0L;
    }
    }
}

/* The FCR31 RM field controls the final IEEE-754 rounding step. The initial
 * cast supplies round-to-nearest-even; nextafter adjusts it by one ULP for
 * the three directed modes without changing the host thread's FP environment. */
static float fpu_round_single(const N64Cpu *c, long double value)
{
    float rounded = (float)value;
    switch (c->fcr31 & 3u) {
    case 1:
        if ((value > 0.0L && (long double)rounded > value) ||
            (value < 0.0L && (long double)rounded < value))
            rounded = nextafterf(rounded, 0.0f);
        break;
    case 2:
        if ((long double)rounded < value)
            rounded = nextafterf(rounded, INFINITY);
        break;
    case 3:
        if ((long double)rounded > value)
            rounded = nextafterf(rounded, -INFINITY);
        break;
    default:
        break;
    }
    return rounded;
}

static double fpu_round_double(const N64Cpu *c, long double value)
{
    double rounded = (double)value;
    switch (c->fcr31 & 3u) {
    case 1:
        if ((value > 0.0L && (long double)rounded > value) ||
            (value < 0.0L && (long double)rounded < value))
            rounded = nextafter(rounded, 0.0);
        break;
    case 2:
        if ((long double)rounded < value)
            rounded = nextafter(rounded, INFINITY);
        break;
    case 3:
        if ((long double)rounded > value)
            rounded = nextafter(rounded, -INFINITY);
        break;
    default:
        break;
    }
    return rounded;
}

static void fpu_begin_instruction(N64Cpu *c)
{
    c->fpu_exception_pending = false;
    c->fcr31 &= ~(0x3fu << 12);
}

static bool fpu_raise(N64Cpu *c, unsigned exceptions)
{
    exceptions &= 0x1fu;
    c->fcr31 |= exceptions << 2;   /* FCSR sticky Flags. */
    c->fcr31 |= exceptions << 12; /* FCSR per-instruction Cause. */
    c->fpu_exception_pending = (exceptions & ((c->fcr31 >> 7) & 0x1fu)) != 0;
    return c->fpu_exception_pending;
}

static bool fpu_convert_integer(N64Cpu *c, unsigned fd, long double source,
                                bool is_long, unsigned mode)
{
    long double rounded = fpu_round_mode(source, mode);
    unsigned exceptions = 0;
    uint64_t result;

    if (!isfinite(source) ||
        (is_long
            ? (rounded < -9223372036854775808.0L || rounded >= 9223372036854775808.0L)
            : (rounded < -2147483648.0L || rounded >= 2147483648.0L))) {
        exceptions = FPU_EX_INVALID;
        result = is_long ? 0x8000000000000000ull : 0x80000000u;
    } else {
        if (rounded != source)
            exceptions |= FPU_EX_INEXACT;
        result = is_long ? (uint64_t)(int64_t)rounded : (uint32_t)(int32_t)rounded;
    }

    if (fpu_raise(c, exceptions))
        return true;
    if (is_long)
        fpr_write64(c, fd, result);
    else
        fpr_write32(c, fd, (uint32_t)result);
    return true;
}

static bool execute_cop1_arithmetic(N64Cpu *c, uint32_t ins)
{
    unsigned fmt = RS(ins), ft = RT(ins), fs = RD(ins);
    unsigned fd = SA(ins), fn = FN(ins);
    bool source_double = fmt == 17u;
    if (fmt != 16u && fmt != 17u && fmt != 20u && fmt != 21u)
        return false;

    fpu_begin_instruction(c);

    /* ABS, MOV, and NEG are bitwise FPR operations. Preserve NaN payloads,
     * including signaling encodings, instead of converting through host FP. */
    if ((fmt == 16u || fmt == 17u) &&
        (fn == 0x05u || fn == 0x06u || fn == 0x07u)) {
        if (fmt == 16u) {
            uint32_t bits = fpr_read32(c, fs);
            if (fn == 0x05u) bits &= 0x7fffffffu;
            else if (fn == 0x07u) bits ^= 0x80000000u;
            fpr_write32(c, fd, bits);
        } else {
            uint64_t bits = fpr_read64(c, fs);
            if (fn == 0x05u) bits &= 0x7fffffffffffffffull;
            else if (fn == 0x07u) bits ^= 0x8000000000000000ull;
            fpr_write64(c, fd, bits);
        }
        return true;
    }

    /* VR4300 conditional register moves (MOVF/MOVT/MOVZ/MOVN). */
    if ((fmt == 16u || fmt == 17u) &&
        (fn == 0x11u || fn == 0x12u || fn == 0x13u)) {
        bool move = false;
        if (fn == 0x11u) {
            unsigned cc = (ft >> 2) & 7u;
            unsigned cc_bit = cc == 0u ? 23u : 24u + cc;
            bool condition = ((c->fcr31 >> cc_bit) & 1u) != 0;
            move = condition == ((ft & 1u) != 0);
        } else if (fn == 0x12u) {
            move = c->gpr[ft] == 0;
        } else {
            move = c->gpr[ft] != 0;
        }
        if (move) {
            if (fmt == 16u)
                fpr_write32(c, fd, fpr_read32(c, fs));
            else
                fpr_write64(c, fd, fpr_read64(c, fs));
        }
        return true;
    }

    long double source;
    if (fmt == 16u) source = (long double)fpr_read_float(c, fs);
    else if (fmt == 17u) source = (long double)fpr_read_double(c, fs);
    else if (fmt == 20u) source = (long double)(int32_t)fpr_read32(c, fs);
    else source = (long double)(int64_t)fpr_read64(c, fs);

    if (fmt == 20u || fmt == 21u) {
        if (fn == 0x20u) {
            float rounded = fpu_round_single(c, source);
            unsigned exceptions = 0;
            if (isfinite(source)) {
                if (fabsl(source) > FLT_MAX)
                    exceptions |= FPU_EX_OVERFLOW | FPU_EX_INEXACT;
                else if ((long double)rounded != source) {
                    exceptions |= FPU_EX_INEXACT;
                    if (fabsl(source) < FLT_MIN)
                        exceptions |= FPU_EX_UNDERFLOW;
                }
            }
            if (fpu_raise(c, exceptions))
                return true;
            fpr_write_float(c, fd, rounded);
            return true;
        }
        if (fn == 0x21u) {
            double rounded = fpu_round_double(c, source);
            unsigned exceptions = 0;
            if (isfinite(source)) {
                if (fabsl(source) > DBL_MAX)
                    exceptions |= FPU_EX_OVERFLOW | FPU_EX_INEXACT;
                else if ((long double)rounded != source) {
                    exceptions |= FPU_EX_INEXACT;
                    if (fabsl(source) < DBL_MIN)
                        exceptions |= FPU_EX_UNDERFLOW;
                }
            }
            if (fpu_raise(c, exceptions))
                return true;
            fpr_write_double(c, fd, rounded);
            return true;
        }
        return false;
    }

    long double rhs = source_double
        ? (long double)fpr_read_double(c, ft)
        : (long double)fpr_read_float(c, ft);

    if (fn >= 0x30u && fn <= 0x3fu) {
        bool unordered = isnan(source) || isnan(rhs);
        bool equal = !unordered && source == rhs;
        bool less = !unordered && source < rhs;
        bool signaling_nan = fpr_is_signaling_nan(c, fs, source_double) ||
                             fpr_is_signaling_nan(c, ft, source_double);
        unsigned exceptions = (unordered && ((fn & 8u) || signaling_nan))
            ? FPU_EX_INVALID : 0u;
        if (fpu_raise(c, exceptions))
            return true;
        unsigned condition = (ins >> 8) & 7u;
        unsigned cc_bit = condition == 0u ? 23u : 24u + condition;
        bool test = ((fn & 1u) && unordered) ||
                    ((fn & 2u) && equal) ||
                    ((fn & 4u) && less);
        if (test) c->fcr31 |= 1u << cc_bit;
        else c->fcr31 &= ~(1u << cc_bit);
        return true;
    }

    if (fn >= 0x08u && fn <= 0x0fu) {
        unsigned mode = fn & 3u;
        bool is_long = fn <= 0x0bu;
        return fpu_convert_integer(c, fd, source, is_long, mode);
    }

    if (fn == 0x24u || fn == 0x25u)
        return fpu_convert_integer(c, fd, source, fn == 0x25u, c->fcr31 & 3u);

    if (fn == 0x20u || fn == 0x21u) {
        unsigned exceptions = 0;
        if (fn == 0x20u) {
            float rounded = fpu_round_single(c, source);
            if (isfinite(source)) {
                if (fabsl(source) > FLT_MAX)
                    exceptions |= FPU_EX_OVERFLOW | FPU_EX_INEXACT;
                else if ((long double)rounded != source) {
                    exceptions |= FPU_EX_INEXACT;
                    if (fabsl(source) < FLT_MIN)
                        exceptions |= FPU_EX_UNDERFLOW;
                }
            }
            if (fpu_raise(c, exceptions))
                return true;
            fpr_write_float(c, fd, rounded);
        } else {
            double rounded = fpu_round_double(c, source);
            if (isfinite(source)) {
                if (fabsl(source) > DBL_MAX)
                    exceptions |= FPU_EX_OVERFLOW | FPU_EX_INEXACT;
                else if ((long double)rounded != source) {
                    exceptions |= FPU_EX_INEXACT;
                    if (fabsl(source) < DBL_MIN)
                        exceptions |= FPU_EX_UNDERFLOW;
                }
            }
            if (fpu_raise(c, exceptions))
                return true;
            fpr_write_double(c, fd, rounded);
        }
        return true;
    }

    long double exact;
    switch (fn) {
    case 0x00: exact = source + rhs; break;
    case 0x01: exact = source - rhs; break;
    case 0x02: exact = source * rhs; break;
    case 0x03: exact = source / rhs; break;
    case 0x04: exact = sqrtl(source); break;
    case 0x05: exact = fabsl(source); break;
    case 0x06: exact = source; break;
    case 0x07: exact = -source; break;
    default: return false;
    }

    unsigned exceptions = 0;
    bool signaling_source = fpr_is_signaling_nan(c, fs, source_double);
    bool signaling_rhs = fn <= 0x03u && fpr_is_signaling_nan(c, ft, source_double);
    if (signaling_source || signaling_rhs ||
        (isnan(exact) && !isnan(source) && !isnan(rhs)) ||
        (fn == 0x04u && source < 0.0L) ||
        (fn == 0x03u && source == 0.0L && rhs == 0.0L)) {
        exceptions |= FPU_EX_INVALID;
    } else if (fn == 0x03u && rhs == 0.0L && isfinite(source)) {
        exceptions |= FPU_EX_DIVZERO;
    } else if (isfinite(source) && (fn == 0x04u || isfinite(rhs))) {
        if (source_double) {
            double rounded = fpu_round_double(c, exact);
            if (fabsl(exact) > DBL_MAX)
                exceptions |= FPU_EX_OVERFLOW | FPU_EX_INEXACT;
            else if ((long double)rounded != exact) {
                exceptions |= FPU_EX_INEXACT;
                if (fabsl(exact) < DBL_MIN)
                    exceptions |= FPU_EX_UNDERFLOW;
            }
        } else {
            float rounded = fpu_round_single(c, exact);
            if (fabsl(exact) > FLT_MAX)
                exceptions |= FPU_EX_OVERFLOW | FPU_EX_INEXACT;
            else if ((long double)rounded != exact) {
                exceptions |= FPU_EX_INEXACT;
                if (fabsl(exact) < FLT_MIN)
                    exceptions |= FPU_EX_UNDERFLOW;
            }
        }
    }

    if (fpu_raise(c, exceptions))
        return true;
    if (source_double)
        fpr_write_double(c, fd, fpu_round_double(c, exact));
    else
        fpr_write_float(c, fd, fpu_round_single(c, exact));
    return true;
}


static void write_cp0_register(N64Cpu *c, unsigned rd, uint64_t value, bool wide)
{
    uint64_t word = sx32((uint32_t)value);
    switch (rd) {
    case CP0_INDEX:
        c->cp0[rd] = value & 0x8000003fu;
        break;
    case CP0_RANDOM:
    case CP0_BADVADDR:
    case CP0_PRID:
    case CP0_LLADDR:
        break;
    case CP0_INDEX:
        c->cp0[rd] = (uint32_t)value & 0x8000001fu;
        break;
    case CP0_ENTRYLO0:
    case CP0_ENTRYLO1:
        c->cp0[rd] = value & 0x03ffffffu;
        break;
    case CP0_CONTEXT:
        c->cp0[rd] = (c->cp0[rd] & 0x007ffff0ull) | ((uint32_t)value & 0xff800000u);
        break;
    case CP0_PAGEMASK:
        c->cp0[rd] = normalize_tlb_page_mask((uint32_t)value);
        break;
    case CP0_WIRED:
        c->cp0[rd] = value & 31u;
        c->cp0[CP0_RANDOM] = 31u;
        break;
    case CP0_COUNT:
        c->cp0[rd] = (uint32_t)value;
        c->count_cycle_remainder = 0;
        break;
    case CP0_ENTRYHI:
        c->cp0[rd] = value & 0xffffe0ffu;
        break;
    case CP0_COMPARE:
        c->cp0[rd] = (uint32_t)value;
        c->cp0[CP0_CAUSE] &= ~(1ull << 15);
        break;
    case CP0_STATUS: {
        /* Preserve implementation-owned/reserved fields while exposing the
         * VR4300 software controls: interrupt masks, KSU, UX/SX/KX, FR,
         * RE, CU, BEV, and the exception-mode stack. */
        const uint32_t writable = 0xf7ffffffu;
        uint32_t previous = (uint32_t)c->cp0[rd];
        uint32_t requested = (uint32_t)value;
        c->cp0[rd] = (previous & ~writable) | (requested & writable);
        break;
    }
    case CP0_CONFIG:
        /* On the VR4300, Config.K0 selects the KSEG0 cache algorithm.
         * The implementation and cache geometry fields are read-only. */
        c->cp0[rd] = (c->cp0[rd] & ~7ull) | ((uint32_t)value & 7u);
        break;
    case CP0_CAUSE:
        c->cp0[rd] = (c->cp0[rd] & ~0x300ull) | (value & 0x300ull);
        break;
    case CP0_EPC:
    case CP0_ERROREPC:
        /* MTC0 writes a sign-extended word, while DMTC0 can install a
         * full 64-bit exception-return address. ERET consumes the full
         * architectural address, including the sign-extended KSEG region. */
        c->cp0[rd] = wide ? (value & ~3ull)
                          : sx32((uint32_t)value & 0xfffffffcu);
        break;
    case CP0_XCONTEXT: {
        /* XContext.PTEBase occupies bits 63:33. Region and BadVPN2 are
         * supplied by address translation and remain read-only. */
        uint64_t requested = wide ? value : sx32((uint32_t)value);
        c->cp0[rd] = (c->cp0[rd] & 0x1ffffffffull) |
                     (requested & 0xfffffffe00000000ull);
        break;
    }
    case CP0_WATCHLO:
        /* WatchLo[31:3] is the address match, with R/W enables in [1:0]. */
        c->cp0[rd] = (uint32_t)value & 0xfffffffbu;
        break;
    case CP0_WATCHHI:
        c->cp0[rd] = (uint32_t)value & 0xffu;
        break;
    default:
        c->cp0[rd] = wide ? value : word;
        break;
    }
}

static void exception(N64Cpu *c, unsigned code, uint64_t bad, bool in_delay_slot, uint64_t branch_pc)
{
    if ((code >= 1u && code <= 5u) || code == 23u)
        c->cp0[CP0_BADVADDR] = bad;
    if (code >= 1u && code <= 5u) {
        c->cp0[CP0_CONTEXT] = (c->cp0[CP0_CONTEXT] & ~0x007ffff0ull) |
                              ((bad >> 9) & 0x007ffff0ull);
        c->cp0[CP0_XCONTEXT] = (c->cp0[CP0_XCONTEXT] & ~0x7ffffff0ull) |
                               ((bad >> 9) & 0x7ffffff0ull);
        c->cp0[CP0_ENTRYHI] = (c->cp0[CP0_ENTRYHI] & 0xffu) | (bad & 0xffffe000ull);
    }
    c->llbit = false;
    c->waiting = false;
    c->cp0[CP0_CAUSE] = (c->cp0[CP0_CAUSE] & ~0x8040007cull) | ((uint64_t)code << 2);
    if (code == 23u) c->cp0[CP0_CAUSE] |= 1ull << 22; /* Watch exception pending. */
    if (in_delay_slot) c->cp0[CP0_CAUSE] |= 0x80000000ull;
    if (!(c->cp0[CP0_STATUS] & 2u)) {
        c->cp0[CP0_EPC] = in_delay_slot ? branch_pc : c->pc;
        c->cp0[CP0_STATUS] |= 2u;
    }
    /* A TLB miss has a dedicated refill vector when EXL was clear.
     * A matching-but-invalid entry (or a modified exception) uses the
     * general exception vector instead. Compare VPNs with each entry's
     * variable page mask and honor the paired EntryLo global bits. */
    bool tlb_refill = false;
    if ((code == 2u || code == 3u) && !(c->cp0[CP0_STATUS] & 2u)) {
        uint32_t vaddr = (uint32_t)bad;
        uint8_t asid = (uint8_t)c->cp0[CP0_ENTRYHI];
        bool matched = false;
        for (unsigned i = 0; i < 32u; i++) {
            const N64TlbEntry *entry = &c->tlb[i];
            uint32_t mask = normalize_tlb_page_mask(entry->page_mask) | 0x1fffu;
            if ((vaddr & ~mask) != (entry->entry_hi & ~mask))
                continue;
            bool global = (entry->entry_lo0 & 1u) && (entry->entry_lo1 & 1u);
            if (!global && (uint8_t)entry->entry_hi != asid)
                continue;
            matched = true;
            break;
        }
        tlb_refill = !matched;
    }

    bool bev = (c->cp0[CP0_STATUS] & (1ull << 22)) != 0;
    if (tlb_refill)
        c->pc = bev ? 0xffffffffbfc00200ull : 0xffffffff80000000ull;
    else
        c->pc = bev ? 0xffffffffbfc00380ull : 0xffffffff80000180ull;
    c->next_pc = c->pc + 4;
}

void n64_cpu_reset(N64Cpu *cpu)
{
    memset(cpu, 0, sizeof(*cpu));
    cpu->pc = 0xffffffffbfc00000ull;
    cpu->next_pc = cpu->pc + 4;
    cpu->delay_slot = false;
    cpu->branch_pc = 0;
    memset(cpu->fpr,0,sizeof(cpu->fpr));
    cpu->fcr31=0;
    cpu->cp0[CP0_PRID] = 0x00000b00u;
    cpu->cp0[CP0_CONFIG] = 0x0006e463u;
    cpu->cp0[CP0_STATUS] = 0x34000000u;
    cpu->cp0[CP0_RANDOM] = 31u;
}

static unsigned cpu_privilege_level(const N64Cpu *c)
{
    uint64_t status = c->cp0[CP0_STATUS];
    if (status & 0x6u)
        return 0u;
    return (unsigned)((status >> 3) & 3u);
}

static int translate_address(N64Cpu *c,uint64_t address,bool write,uint32_t *physical)
{
    unsigned privilege=cpu_privilege_level(c);

    /* XKPHYS is the 64-bit, unmapped kernel physical segment. The VR4300
     * exposes the low 32-bit physical bus to the N64 platform; addresses
     * outside that bus cannot reach a device and raise an address fault. */
    if ((address & 0xc000000000000000ull) == 0x8000000000000000ull) {
        if (privilege != 0u || !(c->cp0[CP0_STATUS] & (1ull << 7)))
            return -3;
        uint64_t phys = address & 0x07ffffffffffffffull;
        if (phys > UINT32_MAX)
            return -3;
        *physical = (uint32_t)phys;
        return 1;
    }

    /* The legacy 32-bit segments are sign-extended by the VR4300. */
    if ((address >> 32) != 0xffffffffu && (address >> 32) != 0u)
        return -3;
    uint32_t v=(uint32_t)address, segment=v>>29;

    /* KSEG0/KSEG1 are direct-mapped physical windows reserved to kernel mode. */
    if ((address>>32)==0xffffffffu && (segment==4u || segment==5u)) {
        if (privilege!=0u)
            return -3;
        *physical=v&0x1fffffffu;
        return 1;
    }

    /* KSEG2/KSEG3 are mapped segments; user mode cannot address them. */
    if ((address>>32)==0xffffffffu && (segment==6u || segment==7u) &&
        privilege>=2u)
        return -3;

    uint8_t asid=(uint8_t)c->cp0[CP0_ENTRYHI];
    for(unsigned i=0;i<32;i++) {
        const N64TlbEntry *e=&c->tlb[i];
        uint32_t mask=normalize_tlb_page_mask(e->page_mask)|0x1fffu;
        if((v&~mask)!=(e->entry_hi&~mask)) continue;
        if(!((e->entry_lo0&1u)&&(e->entry_lo1&1u)) && (uint8_t)e->entry_hi!=asid) continue;
        uint32_t page_size=(mask+1u)>>1;
        uint32_t lo=(v&page_size)?e->entry_lo1:e->entry_lo0;
        if(!(lo&2u)) return -1;
        if(write && !(lo&4u)) return -2;
        uint32_t offset_mask=page_size-1u;
        *physical=(((lo>>6)&0xfffffu)<<12 & ~offset_mask)|(v&offset_mask);
        return 1;
    }
    return 0;
}

static void cpu_advance_clock_cycles(N64Cpu *c, N64Machine *m,
                                       uint32_t cycles)
{
    if (!cycles)
        return;

    /* Advance the shared device timeline first. CP0 Count/Random are local
     * CPU counters, so their exact per-cycle state transitions can be folded
     * into arithmetic instead of iterating once for every PI wait-state cycle.
     * This keeps long cartridge stalls cheap on the Switch without changing
     * the architectural counter values observed by the next instruction. */
    n64_machine_advance_cycles(m, cycles);

    uint64_t count_ticks = (uint64_t)c->count_cycle_remainder + cycles;
    uint32_t count_steps = (uint32_t)(count_ticks >> 1);
    c->count_cycle_remainder = (uint8_t)(count_ticks & 1u);
    if (count_steps) {
        uint32_t count = (uint32_t)c->cp0[CP0_COUNT];
        uint32_t compare = (uint32_t)c->cp0[CP0_COMPARE];
        uint32_t distance = compare - count;
        /* Compare raises a sticky timer interrupt when Count crosses the
         * programmed value, including across the 32-bit counter rollover. */
        if (distance && count_steps >= distance)
            c->cp0[CP0_CAUSE] |= 1ull << 15;
        c->cp0[CP0_COUNT] = (uint32_t)(count + count_steps);
    }

    if (n64_machine_cpu_interrupt_pending(m))
        c->cp0[CP0_CAUSE] |= 1ull << 10;
    else
        c->cp0[CP0_CAUSE] &= ~(1ull << 10);

    /* Random decrements once per CPU cycle and wraps from Wired back to 31.
     * Reduce the elapsed cycles modulo that ring's period in constant time. */
    uint32_t wired = (uint32_t)c->cp0[CP0_WIRED] & 31u;
    uint32_t period = 32u - wired;
    uint32_t random = (uint32_t)c->cp0[CP0_RANDOM] & 31u;
    if (random < wired)
        random = 31u;
    uint32_t phase = random - wired;
    uint32_t decrement = cycles % period;
    uint32_t next_phase = (phase + period - decrement) % period;
    c->cp0[CP0_RANDOM] = wired + next_phase;
}

static bool cpu_watch_match(const N64Cpu *c, uint64_t address,
                              unsigned size, bool write)
{
    uint32_t watch = (uint32_t)c->cp0[CP0_WATCHLO];
    uint32_t enable = write ? 1u : 2u;
    if (!(watch & enable))
        return false;

    /* WatchLo compares the virtual address on an eight-byte granule.
     * WatchHi qualifies the match by the current address-space identifier. */
    uint8_t watch_asid = (uint8_t)c->cp0[CP0_WATCHHI];
    uint8_t current_asid = (uint8_t)c->cp0[CP0_ENTRYHI];
    if (watch_asid != current_asid)
        return false;

    uint32_t first = (uint32_t)address;
    uint32_t last = first + (size ? size - 1u : 0u);
    uint32_t watched = watch & 0xfffffff8u;
    return (first & 0xfffffff8u) == watched ||
           (last & 0xfffffff8u) == watched ||
           (first < watched && last > watched);
}

static bool read_mem(N64Cpu *c,N64Machine *m,uint64_t a,unsigned size,uint64_t *v,unsigned *fault)
{
    uint32_t p;
    if(size>1 && ((uint32_t)a&(size-1))) { *fault=4; return false; }
    int tr=translate_address(c,a,false,&p);
    if(tr<=0) { *fault=(tr==0||tr==-1)?2u:4u; return false; }
    if (cpu_watch_match(c, a, size, false)) { *fault = 23u; return false; }
    /* Cartridge ROM is reached through the PI domain, not RDRAM's cached
     * path. Charge the configured domain latency/pulse/page/release timing
     * before returning data so CPU fetches and loads contend with the RCP. */
    uint32_t wait = n64_machine_pi_cpu_access_cycles(m, p, size);
    if (wait) cpu_advance_clock_cycles(c, m, wait);
    if(size==1){uint8_t x;if(!n64_bus_read8(m,p,&x)){*fault=7;return false;}*v=x;return true;}
    if(size==2){uint16_t x;if(!n64_bus_read16(m,p,&x)){*fault=7;return false;}*v=x;return true;}
    if(size==4){uint32_t x;if(!n64_bus_read32(m,p,&x)){*fault=7;return false;}*v=x;return true;}
    if(!n64_bus_read64(m,p,v)){*fault=7;return false;}return true;
}

static bool write_mem(N64Cpu *c,N64Machine *m,uint64_t a,unsigned size,uint64_t v,unsigned *fault)
{
    uint32_t p;
    if(size>1 && ((uint32_t)a&(size-1))) { *fault=5; return false; }
    int tr=translate_address(c,a,true,&p);
    if(tr<=0) { *fault=tr==0?3u:tr==-1?3u:tr==-2?1u:5u; return false; }
    if (cpu_watch_match(c, a, size, true)) { *fault = 23u; return false; }
    uint32_t pi_wait = n64_machine_pi_cpu_access_cycles(m, p, size);
    if (pi_wait) cpu_advance_clock_cycles(c, m, pi_wait);
    /* RD_LEN/WR_LEN writes are bus-stalled while both SP DMA queue
     * entries are occupied. Advancing the shared machine timeline also
     * lets the RSP and the active DMA retire work before the CPU retries. */
    if (size == 4u &&
        (p == N64_SP_REG_BASE + 8u || p == N64_SP_REG_BASE + 12u)) {
        while (m->sp_dma_count >= 2u)
            cpu_advance_clock_cycles(c, m, 1u);
    }
    bool ok;
    if(size==1)ok=n64_bus_write8(m,p,(uint8_t)v);
    else if(size==2)ok=n64_bus_write16(m,p,(uint16_t)v);
    else if(size==4)ok=n64_bus_write32(m,p,(uint32_t)v);
    else ok=n64_bus_write64(m,p,v);
    if(!ok)*fault=7;
    return ok;
}

bool n64_cpu_boot_hle(N64Cpu *cpu,N64Machine *machine)
{
    if(!cpu||!machine||!machine->rom||!machine->rom->data||
       machine->rom->size<=0x1000u||machine->rdram_size<0x1000u)
        return false;
    if(machine->cic_checksum_checked && !machine->cic_checksum_valid)
        return false;

    uint32_t entry=((uint32_t)machine->rom->data[8]<<24)|
                   ((uint32_t)machine->rom->data[9]<<16)|
                   ((uint32_t)machine->rom->data[10]<<8)|
                   (uint32_t)machine->rom->data[11];
    if(entry<0x80000000u||entry>=0xc0000000u)
        entry=0x80000400u;
    uint32_t physical=entry&0x1fffffffu;
    size_t available=machine->rom->size-0x1000u;
    /* IPL3 copies the first 1 MiB of cartridge program data to the header
     * boot address before transferring control. Keep short homebrew images
     * bounded by their actual size and by installed RDRAM. */
    size_t load_size=available<0x100000u?available:0x100000u;
    if(physical>=machine->rdram_size)
        return false;
    size_t rdram_available=machine->rdram_size-physical;
    if(load_size>rdram_available)
        load_size=rdram_available;
    if(!load_size)
        return false;

    memcpy(machine->rdram+physical,machine->rom->data+0x1000u,load_size);

    /* IPL3's libultra boot block at 0x80000300. */
    uint32_t tv_type=1u; /* NTSC */
    switch(machine->rom->country_code) {
    case 'D': case 'F': case 'I': case 'P': case 'S':
    case 'H': case 'L': case 'M': case 'N': case 'R': case 'C':
        tv_type=0u; /* PAL */
        break;
    case 'B':
        tv_type=2u; /* MPAL */
        break;
    default:
        break;
    }
    uint32_t cic_id=0u;
    switch(machine->cic_model) {
    case N64_CIC_6101: cic_id=1u; break;
    case N64_CIC_6102: cic_id=2u; break;
    case N64_CIC_6103: cic_id=3u; break;
    case N64_CIC_6105: cic_id=5u; break;
    case N64_CIC_6106: cic_id=6u; break;
    default: break;
    }
    static const uint32_t boot_info[7] = {
        0u, 0u, 0xb0000000u, 0u, 0u, 0u, N64_RDRAM_EXPANDED_SIZE
    };
    uint32_t info[7];
    memcpy(info,boot_info,sizeof(info));
    info[0]=tv_type;
    info[4]=cic_id;
    for(unsigned i=0;i<7u;i++) {
        uint32_t value=info[i];
        uint32_t address=0x300u+i*4u;
        machine->rdram[address+0u]=(uint8_t)(value>>24);
        machine->rdram[address+1u]=(uint8_t)(value>>16);
        machine->rdram[address+2u]=(uint8_t)(value>>8);
        machine->rdram[address+3u]=(uint8_t)value;
    }

    n64_cpu_reset(cpu);
    cpu->pc=(uint64_t)(int64_t)(int32_t)entry;
    cpu->next_pc=cpu->pc+4u;
    cpu->gpr[4]=0;
    cpu->gpr[5]=1;
    cpu->gpr[6]=0xffffffffa4001f0cull;
    cpu->gpr[7]=0xffffffffa4001f08ull;
    cpu->gpr[29]=0xffffffffa4001ff0ull;
    cpu->gpr[31]=0xffffffffa4001550ull;
    memset(machine->sp_mem,0,sizeof(machine->sp_mem));
    memset(machine->sp_regs,0,sizeof(machine->sp_regs));
    memset(machine->dpc_regs,0,sizeof(machine->dpc_regs));
    machine->sp_regs[4]=1u; /* SP starts halted until an RSP task is submitted. */
    machine->pif_boot_state=N64_PIF_BOOT_HLE_READY;
    machine->pif_rom_lockout=true;
    machine->pif_reset_enabled=true;
    memset(machine->pif_ram,0,sizeof(machine->pif_ram));
    machine->pif_ram[0x26u]=machine->cic_seed;
    machine->pif_ram[0x27u]=machine->cic_seed;
    machine->pif_ram[63]=0;
    return true;
}

static void cpu_advance_clock(N64Cpu *c, N64Machine *m)
{
    cpu_advance_clock_cycles(c, m, 1u);
}

bool n64_cpu_step(N64Cpu *c, N64Machine *m)
{
    if (!c || !m || c->halted) return false;
    if (m->pif_boot_state == N64_PIF_BOOT_HLE_READY)
        m->pif_boot_state = N64_PIF_BOOT_RUNNING;

    /* WAIT suspends instruction retirement while the machine and RSP clocks
     * continue. An enabled interrupt wakes the CPU and is taken before the
     * instruction following WAIT is fetched. */
    if (c->waiting) {
        cpu_advance_clock(c, m);
        uint64_t pending = c->cp0[CP0_STATUS] & c->cp0[CP0_CAUSE] & 0xff00u;
        if ((c->cp0[CP0_STATUS] & 1u) && !(c->cp0[CP0_STATUS] & 6u) && pending) {
            c->waiting = false;
            exception(c, 0u, 0u, false, 0u);
            return false;
        }
        return true;
    }

    uint64_t raw;
    unsigned fetch_fault=4;
    if (!read_mem(c,m,c->pc,4,&raw,&fetch_fault)) {
        exception(c,fetch_fault,c->pc,c->delay_slot,c->branch_pc);
        cpu_advance_clock(c, m);
        return false;
    }

    uint32_t ins=(uint32_t)raw;
    unsigned op=OP(ins), rs=RS(ins), rt=RT(ins), rd=RD(ins), sa=SA(ins), fn=FN(ins);
    uint64_t a=c->gpr[rs], b=c->gpr[rt], result=0;
    int64_t simm=IMM(ins);
    uint64_t address=a+(uint64_t)simm;
    uint64_t old_pc=c->pc;
    bool in_delay_slot=c->delay_slot;
    uint64_t delay_branch_pc=c->branch_pc;
    c->delay_slot=false;
    c->pc=c->next_pc;
    c->next_pc+=4;
    bool write_rt=false, write_rd=false, take_exception=false;
    unsigned exc=10;
    uint64_t bad=0;

    switch(op) {
    case 0x00:
        switch(fn) {
        case 0x00: result=sx32((uint32_t)b << sa); write_rd=true; break;
        case 0x01:
            if (!(c->cp0[CP0_STATUS] & (1ull << 29))) {
                take_exception = true; exc = 11u;
                c->cp0[CP0_CAUSE] = (c->cp0[CP0_CAUSE] & ~(3ull << 28)) | (1ull << 28);
            } else {
                unsigned cc = (rt >> 2) & 7u;
                unsigned cc_bit = cc == 0u ? 23u : 24u + cc;
                if (((c->fcr31 >> cc_bit) & 1u) == (rt & 1u)) {
                    result = a; write_rd = true;
                }
            }
            break;
        case 0x02: result=sx32((uint32_t)b >> sa); write_rd=true; break;
        case 0x03: result=sx32((uint32_t)((int32_t)b >> sa)); write_rd=true; break;
        case 0x04: result=sx32((uint32_t)b << (a & 31)); write_rd=true; break;
        case 0x06: result=sx32((uint32_t)b >> (a & 31)); write_rd=true; break;
        case 0x07: result=sx32((uint32_t)((int32_t)b >> (a & 31))); write_rd=true; break;
        case 0x08:
            if ((a & 3u) != 0u) { take_exception = true; exc = 4u; }
            else { c->next_pc=a; c->delay_slot=true; c->branch_pc=old_pc; }
            break;
        case 0x09:
            if ((a & 3u) != 0u) { take_exception = true; exc = 4u; }
            else { result=c->next_pc; write_rd=true; c->next_pc=a; c->delay_slot=true; c->branch_pc=old_pc; }
            break;
        case 0x0c: take_exception=true; exc=8; break;
        case 0x0d: take_exception=true; exc=9; break;
        case 0x0a: if (b == 0u) { result = a; write_rd = true; } break;
        case 0x0b: if (b != 0u) { result = a; write_rd = true; } break;
        case 0x0f:
            /* SYNC orders prior RDRAM/device-visible accesses before later
             * operations, including work consumed by asynchronous RDP/RSP
             * execution contexts. */
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            break;
        case 0x10: result=c->hi; write_rd=true; break;
        case 0x11: c->hi=a; break;
        case 0x12: result=c->lo; write_rd=true; break;
        case 0x13: c->lo=a; break;
        case 0x18: { int64_t x=(int32_t)a,y=(int32_t)b,z=x*y; c->lo=sx32((uint32_t)z); c->hi=sx32((uint32_t)((uint64_t)z>>32)); break; }
        case 0x19: { uint64_t z=(uint64_t)(uint32_t)a*(uint32_t)b; c->lo=sx32((uint32_t)z); c->hi=sx32((uint32_t)(z>>32)); break; }
        case 0x1a: {
            int32_t dividend=(int32_t)a, divisor=(int32_t)b;
            if (!divisor) {
                c->lo=sx32(dividend<0 ? 1u : UINT32_MAX);
                c->hi=sx32((uint32_t)dividend);
            } else if (dividend==INT32_MIN && divisor==-1) {
                c->lo=sx32((uint32_t)INT32_MIN);
                c->hi=0;
            } else {
                c->lo=sx32((uint32_t)(dividend/divisor));
                c->hi=sx32((uint32_t)(dividend%divisor));
            }
            break;
        }
        case 0x1b:
            if (!(uint32_t)b) {
                c->lo=sx32(UINT32_MAX);
                c->hi=sx32((uint32_t)a);
            } else {
                c->lo=sx32((uint32_t)a/(uint32_t)b);
                c->hi=sx32((uint32_t)a%(uint32_t)b);
            }
            break;
        case 0x1c: { __int128_t z=(__int128_t)(int64_t)a*(__int128_t)(int64_t)b; c->lo=(uint64_t)z; c->hi=(uint64_t)(z>>64); break; }
        case 0x1d: { __uint128_t z=(__uint128_t)a*(__uint128_t)b; c->lo=(uint64_t)z; c->hi=(uint64_t)(z>>64); break; }
        case 0x1e:
            if (!b) {
                c->lo=((int64_t)a<0) ? 1u : UINT64_MAX;
                c->hi=a;
            } else if (a==0x8000000000000000ull && b==UINT64_MAX) {
                c->lo=a; c->hi=0;
            } else {
                c->lo=(uint64_t)((int64_t)a/(int64_t)b);
                c->hi=(uint64_t)((int64_t)a%(int64_t)b);
            }
            break;
        case 0x1f:
            if (!b) { c->lo=UINT64_MAX; c->hi=a; }
            else { c->lo=a/b; c->hi=a%b; }
            break;
        case 0x20: { int32_t z; if (__builtin_add_overflow((int32_t)a,(int32_t)b,&z)) {take_exception=true;exc=12;} else {result=sx32((uint32_t)z);write_rd=true;} break; }
        case 0x22: { int32_t z; if (__builtin_sub_overflow((int32_t)a,(int32_t)b,&z)) {take_exception=true;exc=12;} else {result=sx32((uint32_t)z);write_rd=true;} break; }
        case 0x21: result=sx32((uint32_t)a+(uint32_t)b); write_rd=true; break;
        case 0x23: result=sx32((uint32_t)a-(uint32_t)b); write_rd=true; break;
        case 0x24: result=a&b; write_rd=true; break;
        case 0x25: result=a|b; write_rd=true; break;
        case 0x26: result=a^b; write_rd=true; break;
        case 0x27: result=~(a|b); write_rd=true; break;
        case 0x2a: result=(int64_t)a<(int64_t)b; write_rd=true; break;
        case 0x2b: result=a<b; write_rd=true; break;
        case 0x2c: { int64_t z; if (__builtin_add_overflow((int64_t)a,(int64_t)b,&z)) {take_exception=true;exc=12;} else {result=(uint64_t)z;write_rd=true;} break; }
        case 0x2d: result=a+b; write_rd=true; break;
        case 0x2e: { int64_t z; if (__builtin_sub_overflow((int64_t)a,(int64_t)b,&z)) {take_exception=true;exc=12;} else {result=(uint64_t)z;write_rd=true;} break; }
        case 0x2f: result=a-b; write_rd=true; break;
        case 0x30: if ((int64_t)a >= (int64_t)b) {take_exception=true;exc=13;} break;
        case 0x31: if (a >= b) {take_exception=true;exc=13;} break;
        case 0x32: if ((int64_t)a < (int64_t)b) {take_exception=true;exc=13;} break;
        case 0x33: if (a < b) {take_exception=true;exc=13;} break;
        case 0x34: if (a == b) {take_exception=true;exc=13;} break;
        case 0x36: if (a != b) {take_exception=true;exc=13;} break;
        case 0x38: result=b<<sa; write_rd=true; break;
        case 0x3a: result=b>>sa; write_rd=true; break;
        case 0x3b: result=(uint64_t)((int64_t)b>>sa); write_rd=true; break;
        case 0x3c: result=b<<(sa+32); write_rd=true; break;
        case 0x3e: result=b>>(sa+32); write_rd=true; break;
        case 0x3f: result=(uint64_t)((int64_t)b>>(sa+32)); write_rd=true; break;
        case 0x14: result=b<<(a&63u); write_rd=true; break;
        case 0x16: result=b>>(a&63u); write_rd=true; break;
        case 0x17: result=(uint64_t)((int64_t)b>>(a&63u)); write_rd=true; break;
        default: take_exception=true; break;
        }
        break;
    case 0x01: {
        if (rt == 8u || rt == 9u || rt == 10u || rt == 11u ||
            rt == 12u || rt == 14u) {
            bool trap = false;
            switch (rt) {
            case 8u:  trap = (int64_t)a >= simm; break;  /* TGEI */
            case 9u:  trap = a >= (uint64_t)simm; break; /* TGEIU */
            case 10u: trap = (int64_t)a < simm; break;   /* TLTI */
            case 11u: trap = a < (uint64_t)simm; break;  /* TLTIU */
            case 12u: trap = a == (uint64_t)simm; break; /* TEQI */
            case 14u: trap = a != (uint64_t)simm; break; /* TNEI */
            default: break;
            }
            if (trap) { take_exception = true; exc = 13; }
            break;
        }
        bool valid = rt == 0u || rt == 1u || rt == 2u || rt == 3u ||
                     rt == 16u || rt == 17u || rt == 18u || rt == 19u;
        if (!valid) { take_exception = true; break; }
        bool bltz = (rt & 1u) == 0u;
        bool likely = (rt & 2u) != 0u;
        bool link = (rt & 16u) != 0u;
        bool taken = bltz ? (int64_t)a < 0 : (int64_t)a >= 0;
        if (taken) {
            if (link) c->gpr[31] = c->next_pc;
            c->next_pc = branch_target(c->pc, simm);
            c->delay_slot = true;
            c->branch_pc = old_pc;
        } else if (likely) {
            c->pc += 4u;
        } else {
            c->delay_slot = true;
            c->branch_pc = old_pc;
        }
        break;
    }
    case 0x02: c->delay_slot=true; c->branch_pc=old_pc; c->next_pc=(c->pc&0xfffffffff0000000ull)|((uint64_t)(ins&0x03ffffffu)<<2); break;
    case 0x03: c->gpr[31]=c->next_pc; c->delay_slot=true; c->branch_pc=old_pc; c->next_pc=(c->pc&0xfffffffff0000000ull)|((uint64_t)(ins&0x03ffffffu)<<2); break;
    case 0x04: c->delay_slot=true; c->branch_pc=old_pc; if (a==b) c->next_pc=branch_target(c->pc,simm); break;
    case 0x05: c->delay_slot=true; c->branch_pc=old_pc; if (a!=b) c->next_pc=branch_target(c->pc,simm); break;
    case 0x06: c->delay_slot=true; c->branch_pc=old_pc; if ((int64_t)a<=0) c->next_pc=branch_target(c->pc,simm); break;
    case 0x07: c->delay_slot=true; c->branch_pc=old_pc; if ((int64_t)a>0) c->next_pc=branch_target(c->pc,simm); break;
    /* Branch-likely instructions annul the delay slot when not taken. */
    case 0x14: /* BEQL */
    case 0x15: /* BNEL */
    case 0x16: /* BLEZL */
    case 0x17: { /* BGTZL */
        bool taken = op == 0x14 ? a == b :
                     op == 0x15 ? a != b :
                     op == 0x16 ? (int64_t)a <= 0 :
                                  (int64_t)a > 0;
        if (taken) {
            c->delay_slot = true;
            c->branch_pc = old_pc;
            c->next_pc = branch_target(c->pc, simm);
        } else {
            c->pc += 4u;
        }
        break;
    }
    case 0x08: { int32_t z; if (__builtin_add_overflow((int32_t)a,(int32_t)simm,&z)) {take_exception=true;exc=12;} else {result=sx32(z);write_rt=true;} break; }
    case 0x09: result=sx32((uint32_t)a+(uint32_t)simm); write_rt=true; break;
    case 0x0a: result=(int64_t)a<simm; write_rt=true; break;
    case 0x0b: result=a<(uint64_t)simm; write_rt=true; break;
    case 0x0c: result=a&UIMM(ins); write_rt=true; break;
    case 0x0d: result=a|UIMM(ins); write_rt=true; break;
    case 0x0e: result=a^UIMM(ins); write_rt=true; break;
    case 0x0f: result=sx32((uint32_t)UIMM(ins)<<16); write_rt=true; break;
    case 0x13: {
        unsigned cop1x_fn = fn;
        unsigned fr = rs, ft = rt, fs = rd, fd = sa;
        if (cop1x_fn == 0x0fu) {
            /* PREFX is a cache/prefetch hint and has no visible architectural result. */
            break;
        }
        if (cop1x_fn == 0x20u || cop1x_fn == 0x21u ||
            cop1x_fn == 0x28u || cop1x_fn == 0x29u ||
            cop1x_fn == 0x30u || cop1x_fn == 0x31u ||
            cop1x_fn == 0x38u || cop1x_fn == 0x39u) {
            bool is_double = (cop1x_fn & 1u) != 0;
            unsigned operation = cop1x_fn & 0x38u;
            fpu_begin_instruction(c);
            long double lhs = is_double ? (long double)fpr_read_double(c, fr) : (long double)fpr_read_float(c, fr);
            long double rhs = is_double ? (long double)fpr_read_double(c, ft) : (long double)fpr_read_float(c, ft);
            long double addend = is_double ? (long double)fpr_read_double(c, fs) : (long double)fpr_read_float(c, fs);
            long double fused = fmal(lhs, rhs,
                operation == 0x28u || operation == 0x38u ? -addend : addend);
            if (operation == 0x30u || operation == 0x38u)
                fused = -fused;
            unsigned exceptions = 0;
            bool signaling_nan = fpr_is_signaling_nan(c, fr, is_double) ||
                                 fpr_is_signaling_nan(c, ft, is_double) ||
                                 fpr_is_signaling_nan(c, fs, is_double);
            bool invalid_product =
                (isinf(lhs) && rhs == 0.0L) || (isinf(rhs) && lhs == 0.0L);
            if (signaling_nan || invalid_product ||
                (isnan(fused) && !isnan(lhs) && !isnan(rhs) && !isnan(addend)))
                exceptions |= FPU_EX_INVALID;
            if (isfinite(lhs) && isfinite(rhs) && isfinite(addend)) {
                if (is_double) {
                    double rounded = fpu_round_double(c, fused);
                    if (fabsl(fused) > DBL_MAX)
                        exceptions |= FPU_EX_OVERFLOW | FPU_EX_INEXACT;
                    else if ((long double)rounded != fused) {
                        exceptions |= FPU_EX_INEXACT;
                        if (fused != 0.0L && fabsl(fused) < DBL_MIN)
                            exceptions |= FPU_EX_UNDERFLOW;
                    }
                } else {
                    float rounded = fpu_round_single(c, fused);
                    if (fabsl(fused) > FLT_MAX)
                        exceptions |= FPU_EX_OVERFLOW | FPU_EX_INEXACT;
                    else if ((long double)rounded != fused) {
                        exceptions |= FPU_EX_INEXACT;
                        if (fused != 0.0L && fabsl(fused) < FLT_MIN)
                            exceptions |= FPU_EX_UNDERFLOW;
                    }
                }
            }
            if (fpu_raise(c, exceptions))
                break;
            if (is_double) fpr_write_double(c, fd, fpu_round_double(c, fused));
            else fpr_write_float(c, fd, fpu_round_single(c, fused));
            break;
        }
        if (cop1x_fn != 0x00u && cop1x_fn != 0x01u && cop1x_fn != 0x05u &&
            cop1x_fn != 0x08u && cop1x_fn != 0x09u && cop1x_fn != 0x0du) {
            take_exception = true;
            break;
        }
        unsigned fpr_index = rd;
        unsigned access_size = (cop1x_fn == 0x00u || cop1x_fn == 0x08u) ? 4u : 8u;
        bool load = cop1x_fn == 0x00u || cop1x_fn == 0x01u || cop1x_fn == 0x05u;
        bool unaligned = cop1x_fn == 0x05u || cop1x_fn == 0x0du;
        uint64_t indexed_address = a + b;
        if (!unaligned && (indexed_address & (access_size - 1u))) {
            take_exception = true;
            exc = load ? 4u : 5u;
            bad = indexed_address;
            break;
        }
        if (load) {
            uint64_t loaded = 0;
            if (unaligned) {
                for (unsigned byte = 0; byte < 8u; byte++) {
                    uint64_t part = 0;
                    unsigned fault = 4u;
                    if (!read_mem(c, m, indexed_address + byte, 1u, &part, &fault)) {
                        take_exception = true; exc = fault; bad = indexed_address; break;
                    }
                    loaded = (loaded << 8) | (uint8_t)part;
                }
            } else if (!read_mem(c, m, indexed_address, access_size, &loaded, &exc)) {
                take_exception = true; bad = indexed_address;
            }
            if (!take_exception) {
                if (access_size == 4u) fpr_write32(c, fpr_index, (uint32_t)loaded);
                else fpr_write64(c, fpr_index, loaded);
            }
        } else {
            uint64_t stored = access_size == 4u ? fpr_read32(c, fpr_index) : fpr_read64(c, fpr_index);
            if (unaligned) {
                for (unsigned byte = 0; byte < 8u; byte++) {
                    unsigned fault = 5u;
                    if (!write_mem(c, m, indexed_address + byte, 1u,
                                   (stored >> (56u - byte * 8u)) & 0xffu, &fault)) {
                        take_exception = true; exc = fault; bad = indexed_address; break;
                    }
                }
            } else if (!write_mem(c, m, indexed_address, access_size, stored, &exc)) {
                take_exception = true; bad = indexed_address;
            }
        }
        break;
    }
    case 0x11:
        if (!(c->cp0[CP0_STATUS] & (1ull << 29))) {
            take_exception=true; exc=11;
            c->cp0[CP0_CAUSE]=(c->cp0[CP0_CAUSE]&~(3ull<<28))|(1ull<<28);
            break;
        }
        if (rs==0) { result=sx32(fpr_read32(c,rd)); write_rt=true; }
        else if (rs==1) { result=fpr_read64(c,rd); write_rt=true; }
        else if (rs==2) { result=rd==31u?sx32(c->fcr31):0u; write_rt=true; }
        else if (rs==4) fpr_write32(c,rd,(uint32_t)b);
        else if (rs==5) fpr_write64(c,rd,b);
        else if (rs==6 && rd==31u) {
            /* FCSR Cause and reserved fields are hardware-owned. Software
             * controls rounding, sticky flags, enables, and FCC/FS state. */
            const uint32_t writable = 0xff800fffu;
            c->fcr31 = (c->fcr31 & ~writable) | ((uint32_t)b & writable);
        }
        else if (rs==8) {
            unsigned cc=(rt>>2)&7u;
            unsigned cc_bit=cc==0u?23u:24u+cc;
            bool condition=((c->fcr31>>cc_bit)&1u)!=0;
            bool likely=(rt&2u)!=0, truth=(rt&1u)!=0;
            if (condition==truth) { c->next_pc=branch_target(c->pc,simm); c->delay_slot=true; c->branch_pc=old_pc; }
            else if (likely) c->pc+=4u;
        } else if (rs==16u || rs==17u || rs==20u || rs==21u) {
            if (!execute_cop1_arithmetic(c, ins)) {
                /* A recognized COP1 format with an unsupported operation
                 * raises Unimplemented Operation, not Reserved Instruction. */
                fpu_begin_instruction(c);
                c->fcr31 |= 1u << 17;
                take_exception = true;
                exc = 15u;
            } else if (c->fpu_exception_pending) {
                take_exception = true;
                exc = 15u;
            }
        } else take_exception=true;
        break;
    case 0x10:
        /* COP0 register access and TLB-management instructions are privileged
         * operations on the VR4300. User and supervisor execution must trap
         * before any CP0 state or TLB entry is observed or modified. */
        if (cpu_privilege_level(c) != 0u) {
            take_exception = true;
            exc = 10u; /* Reserved Instruction / privileged instruction. */
            break;
        }
        if (rs == 0u) {
            result = sx32((uint32_t)c->cp0[rd]);
            write_rt = true;
        } else if (rs == 1u) {
            result = c->cp0[rd];
            write_rt = true;
        } else if (rs == 4u) {
            write_cp0_register(c, rd, b, false);
        } else if (rs == 5u) {
            write_cp0_register(c, rd, b, true);
        } else if (rs == 16u && fn == 0x18u) {
            if (c->cp0[CP0_STATUS] & (1ull << 2)) {
                c->pc = c->cp0[CP0_ERROREPC];
                c->cp0[CP0_STATUS] &= ~(1ull << 2);
            } else {
                c->pc = c->cp0[CP0_EPC];
                c->cp0[CP0_STATUS] &= ~2ull;
            }
            c->next_pc = c->pc + 4u;
            c->delay_slot = false;
            c->branch_pc = 0;
        } else if (rs == 16u && fn == 0x01u) {
            unsigned i = (unsigned)c->cp0[CP0_INDEX] & 31u;
            c->cp0[CP0_PAGEMASK] = normalize_tlb_page_mask(c->tlb[i].page_mask);
            c->cp0[CP0_ENTRYHI] = c->tlb[i].entry_hi & 0xffffe0ffu;
            c->cp0[CP0_ENTRYLO0] = c->tlb[i].entry_lo0 & 0x03ffffffu;
            c->cp0[CP0_ENTRYLO1] = c->tlb[i].entry_lo1 & 0x03ffffffu;
        } else if (rs == 16u && (fn == 0x02u || fn == 0x06u)) {
            unsigned i = fn == 0x02u ? (unsigned)c->cp0[CP0_INDEX] & 31u
                                     : (unsigned)c->cp0[CP0_RANDOM] & 31u;
            c->tlb[i].page_mask = normalize_tlb_page_mask((uint32_t)c->cp0[CP0_PAGEMASK]);
            c->tlb[i].entry_hi = (uint32_t)c->cp0[CP0_ENTRYHI] & 0xffffe0ffu;
            c->tlb[i].entry_lo0 = (uint32_t)c->cp0[CP0_ENTRYLO0] & 0x03ffffffu;
            c->tlb[i].entry_lo1 = (uint32_t)c->cp0[CP0_ENTRYLO1] & 0x03ffffffu;
        } else if (rs == 16u && fn == 0x08u) {
            c->cp0[CP0_INDEX] = 0x80000000u;
            for (unsigned i = 0; i < 32u; i++) {
                N64TlbEntry *entry = &c->tlb[i];
                uint32_t mask = normalize_tlb_page_mask(entry->page_mask) | 0x1fffu;
                if (((uint32_t)c->cp0[CP0_ENTRYHI] & ~mask) ==
                    (entry->entry_hi & ~mask) &&
                    (((entry->entry_lo0 & 1u) && (entry->entry_lo1 & 1u)) ||
                     (uint8_t)entry->entry_hi == (uint8_t)c->cp0[CP0_ENTRYHI])) {
                    c->cp0[CP0_INDEX] = i;
                    break;
                }
            }
        } else if (rs == 16u && fn == 0x20u) {
            c->waiting = true;
        } else {
            take_exception = true;
        }
        break;
    case 0x14: if (a==b) { c->next_pc=branch_target(c->pc,simm); c->delay_slot=true; c->branch_pc=old_pc; } else c->pc+=4; break;
    case 0x15: if (a!=b) { c->next_pc=branch_target(c->pc,simm); c->delay_slot=true; c->branch_pc=old_pc; } else c->pc+=4; break;
    case 0x16: if ((int64_t)a<=0) { c->next_pc=branch_target(c->pc,simm); c->delay_slot=true; c->branch_pc=old_pc; } else c->pc+=4; break;
    case 0x17: if ((int64_t)a>0) { c->next_pc=branch_target(c->pc,simm); c->delay_slot=true; c->branch_pc=old_pc; } else c->pc+=4; break;
    case 0x18: { int64_t z; if (__builtin_add_overflow((int64_t)a,simm,&z)) {take_exception=true;exc=12;} else {result=(uint64_t)z;write_rt=true;} break; }
    case 0x19: result=a+(uint64_t)simm; write_rt=true; break;
    case 0x1a: case 0x1b: { /* LDL/LDR */
        uint64_t word=0; unsigned fault=4, offset=(unsigned)address&7u;
        uint64_t base=address&~7ull;
        if(!read_mem(c,m,base,8,&word,&fault)){take_exception=true;exc=fault;bad=address;break;}
        if(op==0x1a){
            unsigned shift=offset*8u;
            uint64_t preserve=offset?((1ull<<shift)-1ull):0;
            result=(word<<shift)|(b&preserve);
        } else {
            unsigned shift=(7u-offset)*8u;
            uint64_t preserve=offset==7u?0ull:(~0ull<<((offset+1u)*8u));
            result=(word>>shift)|(b&preserve);
        }
        write_rt=true; break;
    }
    case 0x1c: /* Reserved on the VR4300 (MIPS III); 64-bit multiply/divide are SPECIAL functions. */
        take_exception=true; break;
    case 0x31: case 0x35: {
        if (!(c->cp0[CP0_STATUS] & (1ull << 29))) { take_exception=true; exc=11; c->cp0[CP0_CAUSE]=(c->cp0[CP0_CAUSE]&~(3ull<<28))|(1ull<<28); break; }
        unsigned n=op==0x31?4u:8u;
        if(!read_mem(c,m,address,n,&result,&exc)){take_exception=true;bad=address;break;}
        if(n==4u) fpr_write32(c,rt,(uint32_t)result); else fpr_write64(c,rt,result);
        break;
    }
    case 0x39: case 0x3d: {
        if (!(c->cp0[CP0_STATUS] & (1ull << 29))) { take_exception=true; exc=11; c->cp0[CP0_CAUSE]=(c->cp0[CP0_CAUSE]&~(3ull<<28))|(1ull<<28); break; }
        unsigned n=op==0x39?4u:8u;
        uint64_t value=n==4u?fpr_read32(c,rt):fpr_read64(c,rt);
        if(!write_mem(c,m,address,n,value,&exc)){take_exception=true;bad=address;}
        break;
    }
    case 0x20: case 0x24: case 0x30: {
        unsigned n=(op==0x20||op==0x24)?1:4;
        if (!read_mem(c,m,address,n,&result,&exc)) {take_exception=true;bad=address;break;}
        if (op==0x20) result=sx8((uint8_t)result);
        if (op==0x24) result=(uint8_t)result;
        if (op==0x30) {
            uint32_t physical=0;
            (void)translate_address(c,address,false,&physical);
            c->llbit=true;
            c->ll_address=physical;
            c->cp0[CP0_LLADDR]=(physical>>4)&0x0fffffffu;
            c->ll_version=(physical<m->rdram_size&&m->rdram_write_versions)
                ?m->rdram_write_versions[physical/N64_RDRAM_RESERVATION_GRANULE]:0;
            result=sx32((uint32_t)result);
        }
        write_rt=true; break;
    }
    case 0x21: case 0x25: {
        if (!read_mem(c,m,address,2,&result,&exc)) {take_exception=true;bad=address;break;}
        result=op==0x21?sx16((uint16_t)result):(uint16_t)result;write_rt=true;break;
    }
    case 0x22: case 0x26: { /* LWL/LWR */
        uint64_t word=0; unsigned fault=4, offset=(unsigned)address&3u;
        if(!read_mem(c,m,address&~3ull,4,&word,&fault)){take_exception=true;exc=fault;bad=address;break;}
        uint32_t w=(uint32_t)word, old=(uint32_t)b, merged;
        if(op==0x22){
            unsigned shift=offset*8u;
            uint32_t preserve=offset?((1u<<shift)-1u):0u;
            merged=(w<<shift)|(old&preserve);
        } else {
            unsigned shift=(3u-offset)*8u;
            uint32_t preserve=offset==3u?0u:(~0u<<((offset+1u)*8u));
            merged=(w>>shift)|(old&preserve);
        }
        result=sx32(merged);write_rt=true;break;
    }
    case 0x23: case 0x27: case 0x37: {
        unsigned n=(op==0x34||op==0x37)?8:4;
        if (!read_mem(c,m,address,n,&result,&exc)) {take_exception=true;bad=address;break;}
        if(op==0x34) { c->llbit=true; c->ll_address=address&~7ull; }
        if(op==0x23) result=sx32((uint32_t)result);
        else if(op==0x27) result=(uint32_t)result;
        write_rt=true;break;
    }
    case 0x34: { /* LLD */
        if (!read_mem(c,m,address,8,&result,&exc)) {take_exception=true;bad=address;break;}
        {
            uint32_t physical=0;
            (void)translate_address(c,address,false,&physical);
            c->llbit=true;
            c->ll_address=physical;
            c->cp0[CP0_LLADDR]=(physical>>4)&0x0fffffffu;
            c->ll_version=(physical<m->rdram_size&&m->rdram_write_versions)
                ?m->rdram_write_versions[physical/N64_RDRAM_RESERVATION_GRANULE]:0;
        }
        write_rt=true; break;
    }
    case 0x1f: { /* SPECIAL3: EXT and INS bitfield operations. */
        unsigned pos = SA(ins);
        unsigned msb = RD(ins);
        if (fn == 0x00u) { /* EXT rt, rs, pos, size */
            unsigned size = msb + 1u;
            if (pos + size > 32u) {
                take_exception = true;
            } else {
                uint32_t mask = size == 32u ? UINT32_MAX : ((1u << size) - 1u);
                result = (a >> pos) & mask;
                write_rt = true;
            }
        } else if (fn == 0x04u) { /* INS rt, rs, pos, size */
            if (msb < pos) {
                take_exception = true;
            } else {
                unsigned size = msb - pos + 1u;
                uint32_t field_mask = size == 32u ? UINT32_MAX : ((1u << size) - 1u);
                uint32_t shifted_mask = field_mask << pos;
                result = ((uint32_t)b & ~shifted_mask) |
                         (((uint32_t)a & field_mask) << pos);
                result = sx32((uint32_t)result);
                write_rt = true;
            }
        } else {
            take_exception = true;
        }
        break;
    }
    case 0x28: case 0x29: case 0x2b: case 0x3f:
        if (!write_mem(c,m,address,op==0x28?1:op==0x29?2:op==0x2b?4:8,b,&exc)) {take_exception=true;bad=address;}
        break;
    case 0x2a: case 0x2e: { /* SWL/SWR */
        uint64_t base=address&~3ull; unsigned offset=(unsigned)address&3u;
        for(unsigned i=(op==0x2a?offset:0u);i<=(op==0x2a?3u:offset);i++){
            unsigned shift=op==0x2a?24u-(i-offset)*8u:(offset-i)*8u;
            unsigned fault=5;
            if(!write_mem(c,m,(uint64_t)base+i,1,(uint8_t)(b>>shift),&fault)){take_exception=true;exc=fault;bad=address;break;}
        }
        break;
    }
    case 0x2c: case 0x2d: { /* SDL/SDR */
        uint64_t base=address&~7ull; unsigned offset=(unsigned)address&7u;
        for(unsigned i=(op==0x2c?offset:0u);i<=(op==0x2c?7u:offset);i++){
            unsigned shift=op==0x2c?56u-(i-offset)*8u:(offset-i)*8u;
            unsigned fault=5;
            if(!write_mem(c,m,base+i,1,(uint8_t)(b>>shift),&fault)){take_exception=true;exc=fault;bad=address;break;}
        }
        break;
    }
    case 0x38: case 0x3c: {
        unsigned n=op==0x38?4:8;
        if (address & (n - 1u)) {
            take_exception=true; exc=5; bad=address;
        } else {
            uint32_t physical=0;
            int translation=translate_address(c,address,true,&physical);
            if (translation<=0) {
                unsigned store_fault=5;
                if (!write_mem(c,m,address,n,b,&store_fault)) {
                    take_exception=true; exc=store_fault; bad=address;
                }
            } else {
                uint32_t version=(physical<m->rdram_size&&m->rdram_write_versions)
                    ? m->rdram_write_versions[physical/N64_RDRAM_RESERVATION_GRANULE] : 0;
                bool reserved=c->llbit && c->ll_address==physical &&
                              physical<m->rdram_size && c->ll_version==version;
                if (!reserved) result=0;
                else {
                    unsigned store_fault=5;
                    if (!write_mem(c,m,address,n,b,&store_fault)) {
                        take_exception=true; exc=store_fault; bad=address;
                    } else result=1;
                }
            }
        }
        c->llbit=false; write_rt=true; break;
    }
    case 0x2f: { /* CACHE: distinguish index and hit operations. */
        unsigned cache_op = rt;
        bool index_operation =
            cache_op == 0x00u || cache_op == 0x01u ||
            cache_op == 0x04u || cache_op == 0x05u ||
            cache_op == 0x08u || cache_op == 0x09u ||
            cache_op == 0x0cu || cache_op == 0x0du;
        bool hit_operation =
            cache_op == 0x10u || cache_op == 0x11u ||
            cache_op == 0x14u || cache_op == 0x15u ||
            cache_op == 0x18u || cache_op == 0x19u;
        if (index_operation) {
            /* Index operations select a cache line from the virtual index;
             * they do not perform TLB translation or raise address faults. */
            uint32_t index = (uint32_t)address & 0x1fffu;
            (void)index;
        } else if (hit_operation) {
            uint32_t physical = 0;
            int translation = translate_address(c, address, false, &physical);
            (void)physical;
            if (translation <= 0) {
                take_exception = true;
                exc = translation == 0 || translation == -1 ? 2u : 4u;
                bad = address;
            }
        } else {
            take_exception = true;
            exc = 10u;
        }
        break;
    }
    case 0x33: /* PREF is a non-faulting hint on this cache-less implementation. */
        break;
    default: take_exception=true; break;
    }

    if (take_exception) {
        c->pc=old_pc;
        exception(c,exc,bad,in_delay_slot,delay_branch_pc);
        /* A synchronous fault still consumes the issuing CPU cycle and
         * advances the RCP/RSP scheduler before the handler begins. */
        cpu_advance_clock(c, m);
        return false;
    }
    if (write_rt && rt) c->gpr[rt]=result;
    if (write_rd && rd) c->gpr[rd]=result;
    c->gpr[0]=0;
    c->instructions++;
    cpu_advance_clock(c, m);
    uint64_t pending=(c->cp0[CP0_STATUS]&c->cp0[CP0_CAUSE]&0xff00u);
    if ((c->cp0[CP0_STATUS]&1u) && !(c->cp0[CP0_STATUS]&6u) && pending && (!c->delay_slot || in_delay_slot)) {
        c->pc=old_pc;
        exception(c,0,0,in_delay_slot,delay_branch_pc);
        return false;
    }
    return true;
}

void n64_cpu_run(N64Cpu *cpu, N64Machine *machine, uint32_t instruction_budget)
{
    while (instruction_budget-- && !cpu->halted) {
        (void)n64_cpu_step(cpu,machine);
    }
}
