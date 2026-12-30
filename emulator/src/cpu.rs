//! C674x execution. Timing model as tools/sim674.py: a packet reads its operands before any of its results land,
//! results appear after their delay slots, branches after 5, no stalls or caches. Loads and stores run at issue
//! rather than two cycles later (the order between them is the same); peripherals are told the later time.
use crate::board::Board;
use crate::decode::{decode, effects, Ins, Op, CONST0, M_PRE, M_SUB, M_WB, NOPRED};
use std::collections::HashMap;

pub const L2: u32 = 0x1180_0000; pub const L2_SIZE: u32 = 0x4_0000;
pub const DDR: u32 = 0xC000_0000; pub const DDR_SIZE: u32 = 0x400_0000;
const NONE: u32 = u32::MAX;

#[derive(Clone, Copy)]
struct Packet { first: u32, n: u8, idle: u8, snapshot: bool, pc: u32, next_pc: u32, next: u32 }
struct Late { due: u64, op: Op, d: u8, a: u8, b: u8, lo: [u32; 2], hi: [u32; 2] }

pub struct Cpu {
    pub r: [u32; 256],
    snap: [u32; 256],
    pub cycle: u64, pub pc: u32, pub packets: u64,
    ring: [[(u8, u32); 32]; 16], ring_n: [u8; 16], ring_mask: u32,
    late: Vec<Late>,
    br: [(u64, u32); 8], br_n: usize,
    gie: u32, gie_saved: u32, pgie: u32, csr: u32, ier: u32, cr: [u32; 32], tsc_base: u64,
    l2: Vec<u8>, ddr: Vec<u8>, other: HashMap<u32, Box<[u8; 4096]>>,
    code_l2: Vec<u32>, code_ddr: Vec<u32>, packs: Vec<Packet>, ins: Vec<Ins>,
    pub fault: Option<String>, attn: bool, in_isr: bool,
    /// Cycles to let pass after a TSCL read: above 0, code that waits by polling the clock polls less often
    pub warp: u64, owed: u64, debt: u64,
    /// Cycles the host could not supply (see stall)
    pub stalls: u64,
    pub board: Board,
}

#[inline(always)] fn sf(u: u32) -> f32 { if u & 0x7f80_0000 == 0 { f32::from_bits(u & 0x8000_0000) } else { f32::from_bits(u) } }
#[inline(always)] fn fs(f: f32) -> u32 { if f.is_nan() { return 0x7fff_ffff; } let u = f.to_bits(); if u & 0x7f80_0000 == 0 { u & 0x8000_0000 } else { u } }
#[inline(always)] fn dn(u: u64) -> f64 { if u & 0x7ff0 << 48 == 0 { f64::from_bits(u & 1 << 63) } else { f64::from_bits(u) } }
#[inline(always)] fn du(f: f64) -> u64 { if f.is_nan() { return !(1 << 63); } let u = f.to_bits(); if u & 0x7ff0 << 48 == 0 { u & 1 << 63 } else { u } }
fn sat_int(f: f64) -> u32 { if f.is_nan() || f < -2147483648.0 { 0x8000_0000 } else if f > 2147483647.0 { 0x7fff_ffff } else { f as i32 as u32 } }
fn rcp(v: f64) -> f64 {                                 // 8-bit estimate, as RCPSP / RCPDP
    if v == 0.0 { return f64::INFINITY.copysign(v); }
    if v.is_infinite() { return 0f64.copysign(v); }
    let q = 1.0 / v; let b = q.to_bits();
    if b & 0x7ff0 << 48 == 0 { return q; }
    f64::from_bits(b & !((1 << 44) - 1))
}
fn rsqr(v: f64) -> f64 { if v > 0.0 { rcp(v.sqrt()) } else if v == 0.0 { f64::INFINITY } else { f64::NAN } }
#[inline(always)] fn l40(lo: u32, hi: u32) -> i64 { ((lo as u64 | (hi as u64) << 32) << 24) as i64 >> 24 }
fn field(op: Op, v: u32, ab: u32) -> u32 {
    let (a, b) = (ab >> 5 & 31, ab & 31);
    match op {
        Op::ExtuI | Op::ExtuR => v << a >> b,
        Op::ExtI | Op::ExtR => ((v << a) as i32 >> b) as u32,
        _ => {
            if b < a { return v; }
            let m = (((1u64 << (b - a + 1)) - 1) << a) as u32;
            if matches!(op, Op::SetI | Op::SetR) { v | m } else { v & !m }
        }
    }
}

impl Cpu {
    pub fn new(board: Board) -> Self {
        let mut r = [0; 256];
        for v in -16..=31i32 { r[(CONST0 as i32 + 16 + v) as usize] = v as u32; }
        Cpu {
            r, snap: r, cycle: 0, pc: 0, packets: 0, ring: [[(0, 0); 32]; 16], ring_n: [0; 16], ring_mask: 0, late: vec![],
            br: [(0, 0); 8], br_n: 0, gie: 1, gie_saved: 1, pgie: 0, csr: 0x100, ier: 0, cr: [0; 32], tsc_base: 0,
            l2: vec![0; L2_SIZE as usize], ddr: vec![0; DDR_SIZE as usize], other: HashMap::new(),
            code_l2: vec![NONE; L2_SIZE as usize / 4], code_ddr: vec![NONE; DDR_SIZE as usize / 4], packs: vec![], ins: vec![],
            fault: None, attn: false, in_isr: false, warp: 0, owed: 0, debt: 0, stalls: 0, board,
        }
    }
    fn flush_code(&mut self) {
        for p in &self.packs {
            let pc = p.pc;
            if pc.wrapping_sub(L2) < L2_SIZE { self.code_l2[((pc - L2) / 4) as usize] = NONE } else { self.code_ddr[((pc - DDR) / 4) as usize] = NONE }
        }
        self.packs.clear(); self.ins.clear();
    }

    // ---- memory
    fn page(&mut self, a: u32) -> &mut [u8; 4096] { self.other.entry(a >> 12).or_insert_with(|| Box::new([0; 4096])) }
    #[inline(always)] fn ram(&mut self, a: u32, n: u32) -> Option<*mut u8> {
        let o = a.wrapping_sub(DDR); if o <= DDR_SIZE - n { return Some(unsafe { self.ddr.as_mut_ptr().add(o as usize) }); }
        let o = a.wrapping_sub(L2); if o <= L2_SIZE - n { return Some(unsafe { self.l2.as_mut_ptr().add(o as usize) }); }
        None
    }
    #[inline(always)] pub fn read_n(&mut self, a: u32, n: u32) -> u64 {
        let Some(p) = self.ram(a, n) else { return self.read_io(a, n) };
        unsafe { match n { 1 => *p as u64, 2 => (p as *const u16).read_unaligned() as u64, 4 => (p as *const u32).read_unaligned() as u64, _ => (p as *const u64).read_unaligned() } }
    }
    #[inline(always)] pub fn write_n(&mut self, a: u32, n: u32, v: u64) {
        let Some(p) = self.ram(a, n) else { return self.write_io(a, n, v) };
        unsafe { match n { 1 => *p = v as u8, 2 => (p as *mut u16).write_unaligned(v as u16), 4 => (p as *mut u32).write_unaligned(v as u32), _ => (p as *mut u64).write_unaligned(v) } }
    }
    #[cold] #[inline(never)] fn read_io(&mut self, a: u32, n: u32) -> u64 {
        if a >> 24 == 1 { if let Some(v) = self.board.read(a, n, self.cycle + 2) {
            if self.warp > 0 && !self.in_isr && self.owed == 0 { self.owed = self.warp / 16; self.attn = true; }      // polling loops
            return v as u64;
        } }
        let mut b = [0u8; 8];
        for k in 0..n { let x = a.wrapping_add(k); b[k as usize] = self.page(x)[(x & 4095) as usize]; }
        u64::from_le_bytes(b)
    }
    #[cold] #[inline(never)] fn write_io(&mut self, a: u32, n: u32, v: u64) {
        if a >> 24 == 1 {
            let m = if n >= 4 { v as u32 } else { v as u32 & ((1 << (8 * n)) - 1) };
            if self.board.write(a, n, m, self.cycle + 2) { self.attn = true; return; }
        }
        for (k, x) in v.to_le_bytes()[..n as usize].iter().enumerate() { let at = a.wrapping_add(k as u32); self.page(at)[(at & 4095) as usize] = *x; }
    }
    pub fn poke(&mut self, a: u32, data: &[u8]) { for (k, &x) in data.iter().enumerate() { self.write_n(a + k as u32, 1, x as u64); } }

    // ---- decoded packets
    fn lookup(&mut self, pc: u32) -> u32 {
        let slot = if pc.wrapping_sub(L2) < L2_SIZE { self.code_l2[((pc - L2) / 4) as usize] }
            else if pc.wrapping_sub(DDR) < DDR_SIZE { self.code_ddr[((pc - DDR) / 4) as usize] }
            else { self.fault = Some(format!("control reached {pc:#x}, outside memory")); return NONE };
        if slot != NONE { return slot; }
        let mut v: Vec<Ins> = vec![]; let mut a = pc;
        loop {
            let w = self.read_n(a, 4) as u32;
            match decode(w, a) { Ok(i) => v.push(i), Err(e) => { self.fault = Some(e); return NONE } }
            a = a.wrapping_add(4);
            if w & 1 == 0 { break; }
            if v.len() >= 8 { self.fault = Some(format!("execute packet too long at {pc:#x}")); return NONE; }
        }
        let idle = v.iter().map(|i| i.nops).max().unwrap();
        v.retain(|i| i.op != Op::Nop);
        // put every reader of a register before the instruction that writes it, so results can be written directly
        let fx: Vec<_> = v.iter().map(effects).collect();
        let mut left: Vec<usize> = (0..v.len()).collect(); let mut order = vec![]; let mut snapshot = false;
        while !left.is_empty() {
            let ok = left.iter().position(|&j| left.iter().all(|&o| o == j || (fx[j].1 & fx[o].0 == 0 && !(fx[j].2 && fx[o].2 && o < j))));
            match ok { Some(p) => order.push(left.remove(p)), None => { snapshot = true; order = (0..v.len()).collect(); break } }
        }
        let first = self.ins.len() as u32;
        for &j in &order { self.ins.push(v[j]); }
        let id = self.packs.len() as u32;
        self.packs.push(Packet { first, n: v.len() as u8, idle, snapshot, pc, next_pc: a, next: NONE });
        if pc.wrapping_sub(L2) < L2_SIZE { self.code_l2[((pc - L2) / 4) as usize] = id } else { self.code_ddr[((pc - DDR) / 4) as usize] = id }
        id
    }

    // ---- delayed results
    #[inline(always)] fn wd(&mut self, reg: u8, v: u32, delay: u64) {
        let s = ((self.cycle + delay + 1) & 15) as usize; let n = self.ring_n[s] as usize & 31;
        self.ring[s][n] = (reg, v); self.ring_n[s] = n as u8 + 1; self.ring_mask |= 1 << s;
    }
    #[inline(always)] fn wd64(&mut self, reg: u8, v: u64, delay: u64) { self.wd(reg, v as u32, delay); self.wd(reg + 1, (v >> 32) as u32, delay); }
    #[inline(always)] fn land(&mut self, c: u64) {
        let s = (c & 15) as usize;
        if self.ring_mask >> s & 1 == 0 { return; }
        for k in 0..(self.ring_n[s] as usize).min(32) { let (reg, v) = self.ring[s][k]; self.r[reg as usize] = v; }
        self.ring_n[s] = 0; self.ring_mask &= !(1 << s);
        if !self.late.is_empty() { self.late_step(c); }
    }
    /// double-precision sources: the high words are read one or two cycles after the low words
    fn late_step(&mut self, c: u64) {
        let keep = self.cycle; let mut k = 0;
        while k < self.late.len() {
            if self.late[k].due != c { k += 1; continue; }
            let mut l = self.late.swap_remove(k);
            use Op::*;
            if l.op == Mpydp {
                if l.b != 255 {         // first visit: src2's high word; src1's follows a cycle later
                    l.hi[1] = self.r[l.b as usize + 1]; l.b = 255; l.due = c + 1;
                    self.ring_mask |= 1 << ((c + 1) & 15); self.late.push(l); continue;
                }
                l.hi[0] = self.r[l.a as usize + 1];
            } else {
                if l.op != Mpyspdp { l.hi[0] = self.r[l.a as usize + 1]; }
                l.hi[1] = self.r[l.b as usize + 1];
            }
            let (x, y) = (dn(l.lo[0] as u64 | (l.hi[0] as u64) << 32), dn(l.lo[1] as u64 | (l.hi[1] as u64) << 32));
            let (c0, dl, v) = match l.op {
                Adddp => (c - 1, 6, du(x + y)), Subdp => (c - 1, 6, du(x - y)), Mpydp => (c - 2, 9, du(x * y)),
                Mpyspdp => (c - 1, 6, du(sf(l.lo[0]) as f64 * y)),
                Cmpeqdp => (c - 1, 1, (x == y) as u64), Cmpgtdp => (c - 1, 1, (x > y) as u64), _ => (c - 1, 1, (x < y) as u64),
            };
            self.cycle = c0;
            if matches!(l.op, Cmpeqdp | Cmpgtdp | Cmpltdp) { self.wd(l.d, v as u32, dl); }
            else { self.wd(l.d, v as u32, dl - 1); self.wd(l.d + 1, (v >> 32) as u32, dl); }
            self.cycle = keep;
        }
    }
    fn wdp(&mut self, d: u8, v: u64, dl: u64) { self.wd(d, v as u32, dl - 1); self.wd(d + 1, (v >> 32) as u32, dl); }
    #[inline(always)] fn branch(&mut self, t: u32) {
        let due = self.cycle + 6;
        if self.br_n > 0 && self.br[self.br_n - 1].0 == due { self.fault = Some(format!("two branches in one packet at {:#x}", self.pc)); self.attn = true; return; }
        self.br[self.br_n] = (due, t); self.br_n += 1;
    }
    fn take_int(&mut self, pc: u32) -> u32 {
        let p = self.board.ifr & self.ier & 0xFFF0; let n = p.trailing_zeros();
        while self.ring_mask != 0 { self.cycle += 1; self.land(self.cycle); }
        self.board.ifr &= !(1 << n);
        self.cr[6] = pc; self.pgie = self.gie; self.cr[27] = self.gie; self.gie = 0; self.in_isr = true;
        (self.cr[5] & !0x3FF) + 32 * n
    }

    /// The host is behind: take up to n cycles from the program, as slow memory would, while timers and audio go on
    pub fn stall(&mut self, n: u64) { self.debt = n; }

    /// Run to the first packet boundary at or after `until` cycles, or until a fault, a reset or power-off.
    /// The outer loop looks after everything that can redirect control; the inner one just executes packets until
    /// the horizon (the next timer event or `until`) or until an instruction asks for attention.
    pub fn run(&mut self, until: u64) {
        loop {
            if self.br_n > 0 && self.br[0].0 <= self.cycle { self.pc = self.take_branch(); }
            let debt = if self.in_isr { 0 } else { self.debt };
            if self.owed + debt > 0 && self.br_n == 0 && self.ring_mask == 0 {     // nothing in flight: let time pass, up to the next timer event
                let room = (self.board.next_event - self.cycle as f64).max(0.0) as u64;
                let d = debt.min(room); self.debt -= d; self.stalls += d; self.cycle += d + self.owed.min(room - d); self.owed = 0;
            }
            if self.cycle as f64 >= self.board.next_event { self.board.event(); }
            let int = self.board.ifr & self.ier & 0xFFF0 != 0 && self.gie == 1 && self.ier & 2 != 0;
            if int && self.br_n == 0 { self.pc = self.take_int(self.pc); continue; }
            if self.board.flush { self.board.flush = false; self.flush_code(); }
            if self.cycle >= until || self.fault.is_some() || self.board.stop { return; }
            // an interrupt waits for branches in flight, an owed delay also for results: look again after one packet
            self.attn = int || self.owed > 0 || (self.debt > 0 && !self.in_isr);
            let mut horizon = until; if self.board.next_event < until as f64 { horizon = self.board.next_event.ceil() as u64; }
            let mut cur = self.lookup(self.pc); if cur == NONE { return; }
            loop {
                let p = unsafe { *self.packs.get_unchecked(cur as usize) };
                self.pc = p.pc;
                if p.snapshot { self.snap[..64].copy_from_slice(&self.r[..64]); self.exec::<true>(&p) } else { self.exec::<false>(&p) }
                self.packets += 1;
                let from = self.cycle; let mut to = from + 1 + p.idle as u64;
                let mut taken = false;
                if self.br_n > 0 { let due = self.br[0].0; if due <= to { to = due; taken = true; } }
                if self.ring_mask != 0 { self.land(from + 1); if to > from + 1 { for c in from + 2..=to { if self.ring_mask == 0 { break; } self.land(c); } } }
                self.cycle = to;
                if taken { self.pc = self.take_branch(); cur = NONE; } else { self.pc = p.next_pc; }
                if self.attn || to >= horizon { break; }
                if taken { cur = self.lookup(self.pc); if cur == NONE { return; } }
                else if p.next != NONE { cur = p.next; }
                else { let id = self.lookup(p.next_pc); if id == NONE { return; } self.packs[cur as usize].next = id; cur = id; }
            }
        }
    }
    #[inline(always)] fn take_branch(&mut self) -> u32 { let t = self.br[0].1; self.br_n -= 1; for k in 0..self.br_n { self.br[k] = self.br[k + 1]; } t }

    #[inline(always)]
    fn exec<const SNAP: bool>(&mut self, p: &Packet) {
        use Op::*;
        for k in 0..p.n as usize {
            let i = unsafe { *self.ins.get_unchecked(p.first as usize + k) };
            let g = |s: &Self, n: u8| if SNAP { s.snap[n as usize] } else { s.r[n as usize] };
            if i.pred != NOPRED && (g(self, i.pred) != 0) == i.z { continue; }
            let (a, b) = (g(self, i.a), g(self, i.b));
            macro_rules! w { ($v:expr) => {{ let v: u32 = $v; self.r[i.d as usize] = v; }} }
            macro_rules! wl { ($v:expr) => {{ let v = $v as u64; self.r[i.d as usize] = v as u32; self.r[i.d as usize + 1] = (v >> 32) as u32 & 0xff; }} }
            macro_rules! ea { ($align:expr) => {{
                let o = (b << (i.m >> 4)).wrapping_add(i.imm);
                let moved = if i.m & M_SUB != 0 { a.wrapping_sub(o) } else { a.wrapping_add(o) };
                let ea = if i.m & M_PRE != 0 { moved } else { a };
                if ea & $align != 0 { self.fault = Some(format!("misaligned {:?} at {ea:#x}, pc {:#x}", i.op, self.pc)); self.attn = true; return; }
                (ea, moved)
            }} }
            macro_rules! mem {
                ($n:expr, $align:expr, load u64) => {{ let (ea, moved) = ea!($align); if i.m & M_WB != 0 { self.r[i.a as usize] = moved; } let v = self.read_n(ea, 8); self.wd64(i.d, v, 4) }};
                ($n:expr, $align:expr, load $t:ty) => {{ let (ea, moved) = ea!($align); if i.m & M_WB != 0 { self.r[i.a as usize] = moved; } let v = self.read_n(ea, $n) as $t as u32; self.wd(i.d, v, 4) }};
                ($n:expr, $align:expr, store) => {{
                    let (ea, moved) = ea!($align); let mut v = g(self, i.d) as u64; if $n == 8 { v |= (g(self, i.d + 1) as u64) << 32; }
                    if i.m & M_WB != 0 { self.r[i.a as usize] = moved; }
                    self.write_n(ea, $n, v)
                }};
            }
            match i.op {
                Nop => {}
                Mvk | Addkpc => w!(i.imm),
                Mvkh => { let v = g(self, i.d); w!(v & 0xffff | i.imm) }
                Addk => { let v = g(self, i.d); w!(v.wrapping_add(i.imm)) }
                B => self.branch(i.imm),
                Callp => { self.branch(i.imm); w!(p.next_pc) }
                Breg => self.branch(a),
                Bdec => { let v = g(self, i.d); if v as i32 >= 0 { self.branch(i.imm); w!(v.wrapping_sub(1)) } }
                Bpos => if g(self, i.d) as i32 >= 0 { self.branch(i.imm) },
                Birp => { self.branch(self.cr[6]); self.gie = self.cr[27] & 1; self.pgie = self.gie; self.attn = true; self.in_isr = false; }
                Bnrp => self.branch(self.cr[7]),
                Dint => { self.gie_saved = self.gie; self.gie = 0; }
                Rint => { self.gie = self.gie_saved; self.attn = true; }
                MvcTo => { self.attn = true; match i.imm {
                    10 => self.tsc_base = self.cycle,
                    1 => { self.gie = a & 1; self.pgie = a >> 1 & 1; self.csr = a & !3; }
                    2 => self.board.ifr |= a & !3, 3 => self.board.ifr &= !a, 4 => self.ier = a | 1,
                    n => self.cr[n as usize] = a,
                } }
                MvcFrom => { let v = match i.imm {
                    10 => { let v = ((self.cycle - self.tsc_base) * self.board.scale) as u32; if self.warp > 0 && !self.in_isr { self.owed = self.warp; self.attn = true; } v }
                    1 => self.csr & !3 | self.gie | self.pgie << 1, 2 => self.board.ifr, 4 => self.ier, n => self.cr[n as usize] }; w!(v) }
                Add => w!(a.wrapping_add(b)), Sub => w!(a.wrapping_sub(b)), And => w!(a & b), Or => w!(a | b), Xor => w!(a ^ b), Andn => w!(a & !b),
                Cmpeq => w!((a == b) as u32), Cmpgt => w!((a as i32 > b as i32) as u32), Cmpgtu => w!((a > b) as u32),
                Cmplt => w!(((a as i32) < b as i32) as u32), Cmpltu => w!((a < b) as u32),
                Lmbd => w!(if a & 1 == 1 { b.leading_zeros() } else { b.leading_ones() }),
                Norm => w!(if b as i32 >= 0 { b.leading_zeros() - 1 } else { b.leading_ones() - 1 }),
                Subc => w!(if a >= b { (a - b) << 1 | 1 } else { a << 1 }),
                Abs => w!(if a == 0x8000_0000 { 0x7fff_ffff } else { (a as i32).unsigned_abs() }),
                Addsub => { self.r[(i.d | 1) as usize] = a.wrapping_add(b); self.r[(i.d & !1) as usize] = a.wrapping_sub(b); }
                Sat => { let v = l40(b, g(self, i.b + 1)); w!(v.clamp(i32::MIN as i64, i32::MAX as i64) as u32) }
                AddLRR => wl!(a as i32 as i64 + b as i32 as i64), SubLRR => wl!(a as i32 as i64 - b as i32 as i64),
                AddLRP => { let h = g(self, i.b + 1); wl!(a as i32 as i64 + l40(b, h)) }
                AddURR => wl!(a as u64 + b as u64), SubURR => wl!((a as u64).wrapping_sub(b as u64)),
                AddURP => { let h = g(self, i.b + 1); wl!(a as u64 + (b as u64 | ((h & 0xff) as u64) << 32)) }
                Packlh2 => w!(a << 16 | b >> 16), Packh2 => w!(a & 0xffff_0000 | b >> 16), Packhl2 => w!(a & 0xffff_0000 | b & 0xffff), Pack2 => w!(a << 16 | b & 0xffff),
                Packl4 => w!((a >> 16 & 0xff) << 24 | (a & 0xff) << 16 | (b >> 16 & 0xff) << 8 | b & 0xff),
                Packh4 => w!(a & 0xff00_0000 | (a >> 8 & 0xff) << 16 | (b >> 24) << 8 | b >> 8 & 0xff),
                Min2 => w!((a as i16).min(b as i16) as u16 as u32 | (((a >> 16) as i16).min((b >> 16) as i16) as u16 as u32) << 16),
                Max2 => w!((a as i16).max(b as i16) as u16 as u32 | (((a >> 16) as i16).max((b >> 16) as i16) as u16 as u32) << 16),
                Add2 => w!(a.wrapping_add(b) & 0xffff | (a >> 16).wrapping_add(b >> 16) << 16),
                Sub2 => w!(a.wrapping_sub(b) & 0xffff | (a >> 16).wrapping_sub(b >> 16) << 16),
                Shl => { let n = b & 63; w!(if n < 32 { a << n } else { 0 }) }
                Shr => w!((a as i32 >> (b & 63).min(31)) as u32),
                Shru => { let n = b & 63; w!(if n < 32 { a >> n } else { 0 }) }
                Sshl => { let v = (a as i32 as i128) << (b & 63).min(40); w!(v.clamp(i32::MIN as i128, i32::MAX as i128) as u32) }
                ExtuR | ExtR | SetR | ClrR => w!(field(i.op, a, b)),
                ExtuI | ExtI | SetI | ClrI => w!(field(i.op, a, i.imm)),
                AddSh => w!(a.wrapping_add(b << i.m).wrapping_add(i.imm)), SubSh => w!(a.wrapping_sub(b << i.m)),
                Mpy => {
                    let h = |v: u32, hi: u8, sg: u8| { let t = if i.m & hi != 0 { v >> 16 } else { v & 0xffff }; if i.m & sg != 0 { t as i16 as i32 } else { t as i32 } };
                    let x = if i.m & 16 != 0 { a as i32 } else { h(a, 1, 4) };
                    self.wd(i.d, x.wrapping_mul(h(b, 2, 8)) as u32, 1)
                }
                Mpy32 => self.wd(i.d, a.wrapping_mul(b), 3),
                Mpy32P => self.wd64(i.d, (a as i32 as i64 * b as i32 as i64) as u64, 3),
                Mpy32su => self.wd64(i.d, (a as i32 as i64).wrapping_mul(b as i64) as u64, 3),
                Mpy32u => self.wd64(i.d, a as u64 * b as u64, 3),
                Mpy32us => self.wd64(i.d, (a as i64).wrapping_mul(b as i32 as i64) as u64, 3),
                Mpyli => self.wd64(i.d, (a as i16 as i64 * b as i32 as i64) as u64, 3),
                Mpyhi => self.wd64(i.d, ((a >> 16) as i16 as i64 * b as i32 as i64) as u64, 3),
                Rotl => self.wd(i.d, a.rotate_left(b & 31), 1), Mvd => self.wd(i.d, a, 3),
                Addsp => self.wd(i.d, fs(sf(a) + sf(b)), 3), Subsp => self.wd(i.d, fs(sf(a) - sf(b)), 3), Mpysp => self.wd(i.d, fs(sf(a) * sf(b)), 3),
                Intsp => self.wd(i.d, fs(a as i32 as f32), 3), Intspu => self.wd(i.d, fs(a as f32), 3),
                Sptrunc => self.wd(i.d, sat_int(sf(a).trunc() as f64), 3), Spint => self.wd(i.d, sat_int((sf(a) as f64).round_ties_even()), 3),
                Cmpeqsp => w!((sf(a) == sf(b)) as u32), Cmpgtsp => w!((sf(a) > sf(b)) as u32), Cmpltsp => w!((sf(a) < sf(b)) as u32),
                Rcpsp => w!(fs(rcp(sf(a) as f64) as f32)), Rsqrsp => w!(fs(rsqr(sf(a) as f64) as f32)),
                Abssp => w!(if a & 0x7f80_0000 != 0 { a & 0x7fff_ffff } else { 0 }),
                Adddp | Subdp | Mpydp | Mpyspdp | Cmpeqdp | Cmpgtdp | Cmpltdp => {
                    self.late.push(Late { due: self.cycle + 1, op: i.op, d: i.d, a: i.a, b: i.b, lo: [a, b], hi: [0, 0] });
                    self.ring_mask |= 1 << ((self.cycle + 1) & 15);
                }
                Mpysp2dp => self.wdp(i.d, du(sf(a) as f64 * sf(b) as f64), 4),
                Intdp => self.wdp(i.d, du(a as i32 as f64), 4), Intdpu => self.wdp(i.d, du(a as f64), 4),
                Spdp => self.wdp(i.d, du(sf(a) as f64), 1),
                Dptrunc | Dpint | Dpsp | Rcpdp | Rsqrdp | Absdp => {
                    let u = a as u64 | (g(self, i.a + 1) as u64) << 32;
                    match i.op {
                        Dptrunc => self.wd(i.d, sat_int(dn(u).trunc()), 3), Dpint => self.wd(i.d, sat_int(dn(u).round_ties_even()), 3),
                        Dpsp => self.wd(i.d, fs(dn(u) as f32), 3),
                        Rcpdp => self.wdp(i.d, du(rcp(dn(u))) & !0xffff_ffff, 1), Rsqrdp => self.wdp(i.d, du(rsqr(dn(u))) & !0xffff_ffff, 1),
                        _ => self.wdp(i.d, u & !(1 << 63), 1),
                    }
                }
                Ldw => mem!(4, 3, load u32), Ldh => mem!(2, 1, load i16), Ldhu => mem!(2, 1, load u16), Ldb => mem!(1, 0, load i8), Ldbu => mem!(1, 0, load u8),
                Ldnw => mem!(4, 0, load u32), Lddw => mem!(8, 7, load u64), Ldndw => mem!(8, 0, load u64),
                Stw => mem!(4, 3, store), Sth => mem!(2, 1, store), Stb => mem!(1, 0, store), Stnw => mem!(4, 0, store), Stdw => mem!(8, 7, store), Stndw => mem!(8, 0, store),
            }
        }
    }
    /// a digest of the architectural state, for comparing with tools/sim674.py
    pub fn digest(&self) -> u32 {
        let mut h = 0x811c_9dc5u32;
        for v in self.r[..64].iter().chain([&self.pc, &(self.cycle as u32)]) { h = (h ^ v).wrapping_mul(0x0100_0193); }
        h
    }
}
