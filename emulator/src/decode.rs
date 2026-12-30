//! C674x instruction decoder: the 32-bit forms cl6x emits for this repository's apps (same coverage as
//! tools/sim674.py, which is the reference). Operands are register numbers 0..63 (A0-A31, B0-B31); small constants
//! live in pseudo-registers from CONST0 up, so execution never has to ask which kind an operand is.

pub const CONST0: usize = 64;                       // pseudo-register CONST0 + 16 + v holds v, for v in -16..=31
pub const fn k(v: i32) -> u8 { (CONST0 as i32 + 16 + v) as u8 }
pub const NOPRED: u8 = 255;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
#[repr(u8)]
pub enum Op {
    Nop, Dint, Rint, Mvk, Mvkh, Addk, B, Callp, Breg, Birp, Bnrp, Bdec, Bpos, Addkpc, MvcTo, MvcFrom,
    Add, Sub, And, Or, Xor, Andn, Cmpeq, Cmpgt, Cmpgtu, Cmplt, Cmpltu, Lmbd, Norm, Subc, Abs, Addsub, Sat,
    Packlh2, Packh2, Packhl2, Packl4, Packh4, Pack2, Min2, Max2, Add2, Sub2,
    // 40-bit longs: L = signed, U = unsigned; the letters give each operand (R = register, P = pair)
    AddLRR, AddLRP, AddURR, AddURP, SubLRR, SubURR,
    Shl, Shr, Shru, Sshl, ExtuR, ExtR, SetR, ClrR, ExtuI, ExtI, SetI, ClrI,
    AddSh, SubSh,                                   // .D: a +- (b << sh)
    Mpy, Mpy32, Mpy32P, Mpy32su, Mpy32u, Mpy32us, Mpyli, Mpyhi, Rotl, Mvd,
    Addsp, Subsp, Mpysp, Intsp, Intspu, Sptrunc, Spint, Cmpeqsp, Cmpgtsp, Cmpltsp, Rcpsp, Rsqrsp, Abssp,
    Adddp, Subdp, Mpydp, Mpyspdp, Mpysp2dp, Cmpeqdp, Cmpgtdp, Cmpltdp,
    Intdp, Intdpu, Dptrunc, Dpint, Dpsp, Spdp, Rcpdp, Rsqrdp, Absdp,
    Ldw, Ldh, Ldhu, Ldb, Ldbu, Lddw, Ldnw, Ldndw, Stw, Sth, Stb, Stdw, Stnw, Stndw,
}

#[derive(Clone, Copy, Debug)]
pub struct Ins { pub op: Op, pub pred: u8, pub z: bool, pub d: u8, pub a: u8, pub b: u8, pub m: u8, pub nops: u8, pub imm: u32 }

// addressing mode bits (Ins.m for loads and stores; the shift count is in bits 4-5)
pub const M_SUB: u8 = 1; pub const M_PRE: u8 = 2; pub const M_WB: u8 = 4;

fn sx(v: u32, n: u32) -> i32 { ((v << (32 - n)) as i32) >> (32 - n) }

pub fn decode(w: u32, addr: u32) -> Result<Ins, String> {
    use Op::*;
    let err = |what: &str| Err(format!("unsupported {what}: word {w:08x} at {addr:#x}"));
    let mut i = Ins { op: Nop, pred: NOPRED, z: false, d: 0, a: 0, b: 0, m: 0, nops: 0, imm: 0 };
    let (creg, z) = (w >> 29 & 7, w >> 28 & 1);
    if creg == 7 { return err("creg 7"); }
    if creg != 0 { i.pred = [0, 32, 33, 34, 1, 2, 0][creg as usize]; i.z = z == 1; }
    let s = w >> 1 & 1;
    let (dst, src2, src1, x) = (w >> 23 & 31, w >> 18 & 31, w >> 13 & 31, w >> 12 & 1);
    let r = |side: u32, n: u32| (side * 32 + n) as u8;
    let fpk = addr & !31;
    let pcrel = |v: u32, n: u32| fpk.wrapping_add((sx(v, n) << 2) as u32);
    let c5 = k(sx(src1, 5)); let u5 = k(src1 as i32);
    i.d = r(s, dst);
    if w & 0x0002_1ffc == 0 && (w & 0xfffc_0000 == 0 || w & 0xfffc_0000 == 0x1000_0000) {
        let n = (w >> 13 & 15) + 1;
        if w & 0xfffc_0000 == 0 { if n > 9 { return err("IDLE"); } i.nops = (n - 1) as u8; return Ok(i); }
        i.pred = NOPRED;
        i.op = match n { 3 => Dint, 4 => Rint, _ => return err("special") };
        return Ok(i);
    }
    match w >> 2 & 3 {
        1 => return ldst(i, w, addr),
        3 => return ldst15(i, w, s, addr),
        2 => {
            if w >> 4 & 1 == 1 { return dec_l(i, w, s, src2, src1, x, addr); }
            if w >> 5 & 1 == 1 {
                let c = w >> 7 & 0xffff;
                if w >> 6 & 1 == 1 { i.op = Mvkh; i.imm = c << 16; } else { i.op = Mvk; i.imm = sx(c, 16) as u32; }
                return Ok(i);
            }
            i.op = [ExtuI, ExtI, SetI, ClrI][(w >> 6 & 3) as usize];
            i.a = r(s, src2); i.imm = (w >> 13 & 31) << 5 | (w >> 8 & 31);
            return Ok(i);
        }
        _ => {}
    }
    if w >> 4 & 1 == 1 {
        if w >> 5 & 1 == 1 {
            return match w >> 10 & 3 {
                0 | 1 => {                                                          // .M extended
                    i.a = r(s, src1); i.b = r(s ^ x, src2);
                    i.op = match w >> 6 & 31 {
                        0b11000 => Mpy32u, 0b11001 => Mpy32us, 0b10101 => Mpyli, 0b10100 => Mpyhi,
                        0b11101 => { (i.a, i.b) = (i.b, i.a); Rotl }
                        0b11110 => { i.a = i.b; i.b = u5; Rotl }
                        0b00011 => { i.a = i.b; Mvd }
                        0b10110 => { i.b &= !1; Mpyspdp }
                        0b10111 => Mpysp2dp,
                        _ => return err(".M ext"),
                    };
                    Ok(i)
                }
                2 => {                                                              // .D extended
                    let op = w >> 6 & 15;
                    i.b = r(s ^ x, src2);
                    i.a = if matches!(op, 0b1011 | 0b1101 | 0b0011 | 0b0111 | 0b1111) { c5 } else { r(s, src1) };
                    i.op = match op { 0b1010 | 0b1011 => Add, 0b1100 | 0b1101 => Sub, 0b0010 | 0b0011 => Or, 0b0110 | 0b0111 => And,
                        0b1110 | 0b1111 => Xor, 0b0000 => Andn, 0b0100 => Add2, 0b0101 => Sub2, _ => return err(".D ext") };
                    Ok(i)
                }
                _ => {                                                              // .S extended
                    i.a = r(s, src1); i.b = r(s ^ x, src2);
                    i.op = match w >> 6 & 15 { 1 => Add2, 2 => Sub2, 6 => Andn, 5 => { (i.a, i.b) = (i.b, i.a); Sub } 15 => Pack2, _ => return err(".S ext") };
                    Ok(i)
                }
            };
        }
        if w >> 6 & 1 == 1 { i.op = Addk; i.imm = sx(w >> 7 & 0xffff, 16) as u32; return Ok(i); }
        i.imm = pcrel(w >> 7 & 0x1f_ffff, 21);
        if creg == 0 && z == 1 { i.op = Callp; i.d = r(s, 3); i.nops = 5; } else { i.op = B; }
        return Ok(i);
    }
    if w >> 5 & 1 == 1 { return dec_s(i, w, s, dst, src2, src1, x, addr, pcrel); }
    if w >> 6 & 1 == 1 {                                                            // .D
        i.a = r(s, src2);
        let op = w >> 7 & 63;
        if op == 0 { i.op = Mvk; i.imm = sx(src1, 5) as u32; return Ok(i); }
        let (sub, reg, sh) = match op {
            0b010000 => (false, true, 0), 0b010010 => (false, false, 0), 0b010001 => (true, true, 0), 0b010011 => (true, false, 0),
            0b110000 => (false, true, 0), 0b110010 => (false, false, 0), 0b110100 => (false, true, 1), 0b110110 => (false, false, 1),
            0b111000 => (false, true, 2), 0b111010 => (false, false, 2), 0b110001 => (true, true, 0), 0b110011 => (true, false, 0),
            0b110101 => (true, true, 1), 0b110111 => (true, false, 1), 0b111001 => (true, true, 2), 0b111011 => (true, false, 2),
            0b111100 => (false, true, 3), 0b111101 => (false, false, 3), _ => return err(".D"),
        };
        i.op = if sub { SubSh } else { AddSh };
        i.b = if reg { r(s, src1) } else { u5 }; i.m = sh;
        return Ok(i);
    }
    // .M classic. Ins.m for Mpy: bit 0/1 = high half of a/b, bit 2/3 = a/b signed, bit 4 = a used whole (constant)
    i.a = r(s, src1); i.b = r(s ^ x, src2);
    let (op, m) = match w >> 7 & 31 {
        0b11001 => (Mpy, 0b01100), 0b11000 => { i.a = c5; (Mpy, 0b11100) } 0b11111 => (Mpy, 0), 0b11101 => (Mpy, 0b01000),
        0b11011 => (Mpy, 0b00100), 0b11110 => { i.a = c5; (Mpy, 0b10100) } 0b00001 => (Mpy, 0b01111), 0b00111 => (Mpy, 0b00011),
        0b00101 => (Mpy, 0b01011), 0b00011 => (Mpy, 0b00111), 0b01001 => (Mpy, 0b01101), 0b01111 => (Mpy, 0b00001),
        0b10001 => (Mpy, 0b01110), 0b10111 => (Mpy, 0b00010), 0b10000 => (Mpy32, 0), 0b10100 => (Mpy32P, 0),
        0b10110 => (Mpy32su, 0), 0b11100 => (Mpysp, 0), 0b01110 => (Mpydp, 0), _ => return err(".M"),
    };
    i.op = op; i.m = m;
    Ok(i)
}

fn dec_l(mut i: Ins, w: u32, s: u32, src2: u32, src1: u32, x: u32, addr: u32) -> Result<Ins, String> {
    use Op::*;
    let err = |what: &str| Err(format!("unsupported {what}: word {w:08x} at {addr:#x}"));
    let r = |side: u32, n: u32| (side * 32 + n) as u8;
    let (own1, own2, x1, x2) = (r(s, src1), r(s, src2), r(s ^ x, src1), r(s ^ x, src2));
    let c5 = k(sx(src1, 5)); let u5 = k(src1 as i32);
    let e = |v: u8| v & !1;
    let op = w >> 5 & 127;
    if op == 0b0011010 {
        return match src1 { 5 => { i.op = Mvk; i.imm = sx(src2, 5) as u32; Ok(i) } 0 => { i.op = Abs; i.a = x2; Ok(i) } _ => err(".L unary") };
    }
    let (o, a, b) = match op {
        0b0001100 => (Addsub, own1, x2),
        0b0000011 => (Add, own1, x2), 0b0000010 => (Add, c5, x2),
        0b0100011 => (AddLRR, own1, x2), 0b0100001 => (AddLRP, x1, e(own2)), 0b0100000 => (AddLRP, c5, e(own2)),
        0b0101011 => (AddURR, own1, x2), 0b0101001 => (AddURP, x1, e(own2)),
        0b0000111 => (Sub, own1, x2), 0b0010111 => (Sub, x1, own2), 0b0000110 => (Sub, c5, x2),
        0b0100111 => (SubLRR, own1, x2), 0b0110111 => (SubLRR, x1, own2),
        0b0101111 => (SubURR, own1, x2), 0b0111111 => (SubURR, x1, own2),
        0b1001011 => (Subc, own1, x2),
        0b1111111 => (Or, own1, x2), 0b1111110 => (Or, c5, x2), 0b1111011 => (And, own1, x2), 0b1111010 => (And, c5, x2),
        0b1101111 => (Xor, own1, x2), 0b1101110 => (Xor, c5, x2), 0b1111100 => (Andn, own1, x2),
        0b1010011 => (Cmpeq, own1, x2), 0b1010010 => (Cmpeq, c5, x2), 0b1000111 => (Cmpgt, own1, x2), 0b1000110 => (Cmpgt, c5, x2),
        0b1001111 => (Cmpgtu, own1, x2), 0b1001110 => (Cmpgtu, u5, x2), 0b1010111 => (Cmplt, own1, x2), 0b1010110 => (Cmplt, c5, x2),
        0b1011111 => (Cmpltu, own1, x2), 0b1011110 => (Cmpltu, u5, x2), 0b1101011 => (Lmbd, own1, x2), 0b1101010 => (Lmbd, c5, x2),
        0b1100011 => (Norm, x2, x2), 0b1000000 => (Sat, e(own2), e(own2)),
        0b0011011 => (Packlh2, own1, x2), 0b0011110 => (Packh2, own1, x2), 0b0011100 => (Packhl2, own1, x2),
        0b1101000 => (Packl4, own1, x2), 0b1101001 => (Packh4, own1, x2), 0b0000000 => (Pack2, own1, x2),
        0b1000001 => (Min2, own1, x2), 0b1000010 => (Max2, own1, x2),
        0b0010000 | 0b1110000 => (Addsp, own1, x2), 0b0010001 | 0b1110001 => (Subsp, own1, x2),
        0b0010101 => (Subsp, x1, own2), 0b1110101 => (Subsp, x2, own1),
        0b0011000 | 0b1110010 => (Adddp, e(own1), e(x2)), 0b0011001 | 0b1110011 => (Subdp, e(own1), e(x2)),
        0b0011101 => (Subdp, e(x1), e(own2)), 0b1110111 => (Subdp, e(x2), e(own1)),
        0b1001010 => (Intsp, x2, x2), 0b1001001 => (Intspu, x2, x2), 0b0001011 => (Sptrunc, x2, x2), 0b0001010 => (Spint, x2, x2),
        0b0111001 => (Intdp, x2, x2), 0b0111011 => (Intdpu, x2, x2),
        0b0000001 => (Dptrunc, e(x2), e(x2)), 0b0001000 => (Dpint, e(x2), e(x2)), 0b0001001 => (Dpsp, e(x2), e(x2)),
        _ => return err(".L"),
    };
    i.op = o; i.a = a; i.b = b;
    Ok(i)
}

#[allow(clippy::too_many_arguments)]
fn dec_s(mut i: Ins, w: u32, s: u32, dst: u32, src2: u32, src1: u32, x: u32, addr: u32, pcrel: impl Fn(u32, u32) -> u32) -> Result<Ins, String> {
    use Op::*;
    let r = |side: u32, n: u32| (side * 32 + n) as u8;
    let n = (w >> 13 & 7) as u8;
    match w & 0x1ffc {
        0x0120 => { i.op = B; i.imm = pcrel(w >> 16 & 0xfff, 12); i.nops = n; return Ok(i); }
        0x0160 => { i.op = Addkpc; i.imm = pcrel(w >> 16 & 0x7f, 7); i.nops = n; return Ok(i); }
        0x1020 | 0x0020 => { i.op = if w & 0x1000 != 0 { Bdec } else { Bpos }; i.imm = pcrel(w >> 13 & 0x3ff, 10); return Ok(i); }
        _ => {}
    }
    let (own1, x2) = (r(s, src1), r(s ^ x, src2));
    let c5 = k(sx(src1, 5)); let u5 = k(src1 as i32);
    let e = |v: u8| v & !1;
    let (o, a, b) = match w >> 6 & 63 {
        0b000011 if src2 == 6 => (Birp, 0, 0), 0b000011 if src2 == 7 => (Bnrp, 0, 0),
        0b001101 => { if dst != 0 || src1 != 0 { i.nops = n; } (Breg, x2, x2) }
        0b001110 => { i.imm = dst; (MvcTo, r(1 ^ x, src2), 0) }
        0b001111 => { i.imm = src2; i.d = r(1, dst); (MvcFrom, 0, 0) }
        0b000010 => (Spdp, x2, x2), 0b101101 => (Rcpdp, e(x2), e(x2)), 0b111101 => (Rcpsp, x2, x2),
        0b111110 => (Rsqrsp, x2, x2), 0b101110 => (Rsqrdp, e(x2), e(x2)), 0b111100 => (Abssp, x2, x2), 0b101100 => (Absdp, e(x2), e(x2)),
        0b000111 => (Add, own1, x2), 0b000110 => (Add, c5, x2), 0b010111 => (Sub, own1, x2), 0b010110 => (Sub, c5, x2),
        0b011111 => (And, own1, x2), 0b011110 => (And, c5, x2), 0b011011 => (Or, own1, x2), 0b011010 => (Or, c5, x2),
        0b001011 => (Xor, own1, x2), 0b001010 => (Xor, c5, x2),
        0b110011 => (Shl, x2, own1), 0b110010 => (Shl, x2, u5), 0b110111 => (Shr, x2, own1), 0b110110 => (Shr, x2, u5),
        0b100111 => (Shru, x2, own1), 0b100110 => (Shru, x2, u5), 0b100011 => (Sshl, x2, own1), 0b100010 => (Sshl, x2, u5),
        0b101011 => (ExtuR, x2, own1), 0b101111 => (ExtR, x2, own1), 0b111011 => (SetR, x2, own1), 0b111111 => (ClrR, x2, own1),
        0b000001 => (Add2, own1, x2), 0b010001 => (Sub2, own1, x2),
        0b111000 => (Cmpeqsp, own1, x2), 0b111001 => (Cmpgtsp, own1, x2), 0b111010 => (Cmpltsp, own1, x2),
        0b101000 => (Cmpeqdp, e(own1), e(x2)), 0b101001 => (Cmpgtdp, e(own1), e(x2)), 0b101010 => (Cmpltdp, e(own1), e(x2)),
        _ => return Err(format!("unsupported .S: word {w:08x} at {addr:#x}")),
    };
    i.op = o; i.a = a; i.b = b;
    Ok(i)
}

fn ldst(mut i: Ins, w: u32, addr: u32) -> Result<Ins, String> {
    use Op::*;
    let (y, mode) = (w >> 7 & 1, w >> 9 & 15);
    let (op, mut sh) = match (w >> 8 & 1, w >> 4 & 7) {
        (0, 0) => (Ldhu, 1), (0, 1) => (Ldbu, 0), (0, 2) => (Ldb, 0), (0, 3) => (Stb, 0), (0, 4) => (Ldh, 1), (0, 5) => (Sth, 1),
        (0, 6) => (Ldw, 2), (0, 7) => (Stw, 2), (1, 6) => (Lddw, 3), (1, 4) => (Stdw, 3), (1, 2) => (Ldndw, 3), (1, 7) => (Stndw, 3),
        (1, 3) => (Ldnw, 2), (1, 5) => (Stnw, 2), _ => return Err(format!("unsupported load/store {w:08x} at {addr:#x}")),
    };
    if matches!(op, Ldndw | Stndw) { i.d &= !1; if w >> 23 & 1 == 0 { sh = 0; } }
    let off = w >> 13 & 31;
    i.b = if mode & 4 != 0 { (y * 32 + off) as u8 } else { k(off as i32) };
    let sub = if mode & 1 == 0 { M_SUB } else { 0 };
    i.m = sub | sh << 4 | match mode & 0b1010 {
        0b0000 => M_PRE, 0b1000 => M_PRE | M_WB, 0b1010 => M_WB,
        _ => return Err(format!("unsupported address mode {w:08x} at {addr:#x}")),
    };
    i.op = op; i.a = (y * 32 + (w >> 18 & 31)) as u8;
    Ok(i)
}

fn ldst15(mut i: Ins, w: u32, s: u32, addr: u32) -> Result<Ins, String> {
    use Op::*;
    let c = w >> 8 & 0x7fff;
    i.a = if w >> 7 & 1 == 1 { 47 } else { 46 }; i.b = k(0); i.d = (s * 32 + (w >> 23 & 31)) as u8;
    let op = w >> 4 & 7;
    if w >> 28 == 1 {                                                               // ADDAB/H/W B14/B15, ucst15
        let sh = match op { 3 => 0, 5 => 1, 7 => 2, _ => return Err(format!("unsupported adda15 {w:08x} at {addr:#x}")) };
        i.pred = NOPRED; i.op = AddSh; i.imm = c << sh; return Ok(i);
    }
    let (o, sh) = [(Ldhu, 1), (Ldbu, 0), (Ldb, 0), (Stb, 0), (Ldh, 1), (Sth, 1), (Ldw, 2), (Stw, 2)][op as usize];
    i.op = o; i.imm = c << sh; i.m = M_PRE;
    Ok(i)
}

pub fn is_store(op: Op) -> bool { use Op::*; matches!(op, Stw | Sth | Stb | Stdw | Stnw | Stndw) }
pub fn is_load(op: Op) -> bool { use Op::*; matches!(op, Ldw | Ldh | Ldhu | Ldb | Ldbu | Lddw | Ldnw | Ldndw) }

/// (registers read at issue, registers written with no delay slot, must keep its place among other such instructions)
pub fn effects(i: &Ins) -> (u64, u64, bool) {
    use Op::*;
    let bit = |r: u8| if r < 64 { 1u64 << r } else { 0 };
    let pair = |r: u8| bit(r) | bit(r | 1);
    let mut rd = if i.pred != NOPRED { bit(i.pred) } else { 0 };
    let mut wr = 0u64; let mut ordered = false;
    match i.op {
        Nop | Dint | Rint | B | Birp | Bnrp => ordered = i.op != Nop,
        Mvk | Addkpc => wr = bit(i.d),
        Callp => { wr = bit(i.d); ordered = true }
        Mvkh | Addk => { rd |= bit(i.d); wr = bit(i.d) }
        Bdec => { rd |= bit(i.d); wr = bit(i.d); ordered = true }
        Bpos => { rd |= bit(i.d); ordered = true }
        Breg | MvcTo => { rd |= bit(i.a); ordered = true }
        MvcFrom => { wr = bit(i.d); ordered = true }
        op if is_load(op) || is_store(op) => {
            rd |= bit(i.a) | bit(i.b); ordered = true;
            if i.m & M_WB != 0 { wr |= bit(i.a) }
            if is_store(op) { rd |= if matches!(op, Stdw | Stndw) { pair(i.d) } else { bit(i.d) } }
        }
        AddLRR | AddURR | SubLRR | SubURR | Addsub => { rd |= bit(i.a) | bit(i.b); wr = bit(i.d) | bit(i.d ^ 1) | bit(i.d + 1) }
        AddLRP | AddURP => { rd |= bit(i.a) | pair(i.b); wr = bit(i.d) | bit(i.d + 1) }
        Sat => { rd |= pair(i.b); wr = bit(i.d) }
        Adddp | Subdp | Mpydp | Mpyspdp | Cmpeqdp | Cmpgtdp | Cmpltdp | Dptrunc | Dpint | Dpsp | Rcpdp | Rsqrdp | Absdp => rd |= pair(i.a) | pair(i.b),
        Mpy | Mpy32 | Mpy32P | Mpy32su | Mpy32u | Mpy32us | Mpyli | Mpyhi | Rotl | Mvd | Addsp | Subsp | Mpysp | Intsp | Intspu
        | Sptrunc | Spint | Mpysp2dp | Intdp | Intdpu | Spdp => rd |= bit(i.a) | bit(i.b),
        _ => { rd |= bit(i.a) | bit(i.b); wr = bit(i.d) }
    }
    (rd, wr, ordered)
}
