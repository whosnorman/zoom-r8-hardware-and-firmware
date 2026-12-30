//! USB0 (TI wrapper + Mentor MUSB core, peripheral mode) and the computer at the other end of the cable: it enumerates
//! the app as a Mac does, opens the CDC serial port and moves console bytes. Behaviour as tools/r8usb.py. The mass
//! storage interface is enumerated but the host never sends it a command.
use std::collections::{HashMap, VecDeque};

#[derive(Default)]
struct Ep { txmaxp: u32, rxmaxp: u32, txrdy: bool, rxrdy: bool, tx: VecDeque<u8>, rx: VecDeque<u8>, txbits: u32, rxbits: u32 }
#[derive(Default)]
struct Ep0 { rx: bool, tx: bool, dataend: bool, sendstall: bool, sentstall: bool, setupend: bool, rxb: VecDeque<u8>, txb: VecDeque<u8> }

#[derive(Clone, Copy, PartialEq, Debug)]
enum H { Detached, Delay(u64, Next), WaitFree, In, OutSetup, OutData, NoData, Configured }
#[derive(Clone, Copy, PartialEq, Debug)]
enum Next { Reset, Step, StatusDone }

pub struct Usb {
    cfg: u32, ctrlr: u32, intsrc: u32, power: u32, faddr: u32, index: usize, devctl: u32,
    regs: HashMap<(u32, usize), u32>, wrap: HashMap<u32, u32>, ep: [Ep; 5], c0: Ep0,
    h: H, step: usize, host_addr: u32, got: usize, deadline: u64,
    pub console_in: VecDeque<u8>, pub console_out: Vec<u8>, errors: u32,
    /// a computer is on the cable
    pub cable: bool,
}
/// The host's requests in order: (setup packet, data to send). An empty setup is a bus reset.
const STEPS: &[(&[u8], &[u8])] = &[
    (&[], &[]), (&[0x80, 6, 0, 1, 0, 0, 64, 0], &[]), (&[], &[]), (&[0, 5, 7, 0, 0, 0, 0, 0], &[]), (&[0x80, 6, 0, 1, 0, 0, 18, 0], &[]),
    (&[0x80, 6, 0, 2, 0, 0, 9, 0], &[]), (&[0x80, 6, 0, 2, 0, 0, 255, 0], &[]), (&[0x80, 6, 0, 3, 0, 0, 255, 0], &[]),
    (&[0x80, 6, 2, 3, 9, 4, 255, 0], &[]), (&[0x80, 6, 3, 3, 9, 4, 255, 0], &[]), (&[0x80, 6, 0, 6, 0, 0, 10, 0], &[]),
    (&[0x80, 0, 0, 0, 0, 0, 2, 0], &[]), (&[0, 9, 1, 0, 0, 0, 0, 0], &[]), (&[0x80, 8, 0, 0, 0, 0, 1, 0], &[]),
    (&[0x21, 0x20, 0, 0, 0, 0, 7, 0], &[0, 0xC2, 1, 0, 0, 0, 8]), (&[0xA1, 0x21, 0, 0, 0, 0, 7, 0], &[]), (&[0x21, 0x22, 3, 0, 0, 0, 0, 0], &[]),
    (&[0xA1, 0xFE, 0, 0, 2, 0, 1, 0], &[]),
];

impl Usb {
    pub fn new() -> Self {
        Usb { cfg: 0xEF00, ctrlr: 0, intsrc: 0, power: 0, faddr: 0, index: 0, devctl: 0, regs: HashMap::new(), wrap: HashMap::new(),
            ep: Default::default(), c0: Ep0::default(), h: H::Detached, step: 0, host_addr: 0, got: 0, deadline: 0,
            console_in: VecDeque::new(), console_out: vec![], errors: 0, cable: true }
    }
    fn forced(&self) -> bool { self.cfg >> 13 & 3 == 2 }                 // the R8 only connects with device mode forced
    fn phy_up(&self) -> bool { self.cfg & (1 << 15 | 1 << 10 | 1 << 9) == 0 && self.cfg & 15 == 2 }
    fn pullup(&self) -> bool { self.power & 0x40 != 0 && self.phy_up() && self.forced() }
    pub fn state(&self) -> &'static str { match self.h { H::Detached => "off", H::Configured => "open", _ => "connected" } }
    pub fn cfgchip2(&self) -> u32 { self.cfg | (self.phy_up() as u32) << 17 }
    pub fn set_cfgchip2(&mut self, v: u32, now: u64) { self.cfg = v & !(1 << 17); self.tick(now); }

    fn csr0(&self) -> u32 { let c = &self.c0; c.rx as u32 | (c.tx as u32) << 1 | (c.sentstall as u32) << 2 | (c.dataend as u32) << 3 | (c.setupend as u32) << 4 | (c.sendstall as u32) << 5 }
    pub fn read(&mut self, o: u32, size: u32, now: u64) -> u32 {
        self.tick(now);
        if o < 0x400 {
            return match o { 0x04 => { let r = self.ctrlr; self.ctrlr &= !1; r } 0x20 => self.intsrc, _ => *self.wrap.get(&o).unwrap_or(&0) };
        }
        let o = o - 0x400; let n = self.index;
        if (0x20..0x34).contains(&o) {
            let k = (o as usize - 0x20) / 4; let q = if k == 0 { &mut self.c0.rxb } else { &mut self.ep[k].rx };
            return (0..size).fold(0, |v, b| v | (q.pop_front().unwrap_or(0) as u32) << (8 * b));
        }
        let e = &self.ep[n.min(4)];
        match o {
            0x00 => self.faddr, 0x01 => self.power, 0x0E => n as u32,
            0x60 => (if self.forced() { 0x99 } else { 0x80 }) | self.devctl & 1,
            0x12 if n == 0 => self.csr0(), 0x12 => e.txrdy as u32 | (!e.tx.is_empty() as u32) << 1 | e.txbits,
            0x16 => e.rxrdy as u32 | e.rxbits,
            0x18 => if n == 0 { self.c0.rxb.len() as u32 } else { e.rx.len() as u32 },
            0x10 => e.txmaxp, 0x14 => e.rxmaxp,
            _ => *self.regs.get(&(o, n)).unwrap_or(&0),
        }
    }
    pub fn write(&mut self, o: u32, size: u32, v: u32, now: u64) {
        if o < 0x400 { match o { 0x04 => self.ctrlr = v, 0x28 => self.intsrc &= !v, _ => { self.wrap.insert(o, v); } } return; }
        let o = o - 0x400; let n = self.index.min(4);
        if (0x20..0x34).contains(&o) {
            let k = (o as usize - 0x20) / 4; let q = if k == 0 { &mut self.c0.txb } else { &mut self.ep[k].tx };
            q.extend(&v.to_le_bytes()[..size as usize]); return;
        }
        let e = &mut self.ep[n];
        match o {
            0x00 => self.faddr = v & 0x7F, 0x01 => self.power = v, 0x0E => self.index = v as usize & 15, 0x60 => self.devctl = v,
            0x12 if n == 0 => {
                let c = &mut self.c0;
                if v & 0x40 != 0 { c.rx = false; } if v & 0x80 != 0 { c.setupend = false; } if v & 2 != 0 { c.tx = true; }
                if v & 8 != 0 { c.dataend = true; } if v & 0x20 != 0 { c.sendstall = true; } if v & 4 == 0 { c.sentstall = false; }
            }
            0x12 => { if v & 8 != 0 { e.tx.clear(); e.txrdy = false; } e.txbits = v & 0xA400; if v & 1 != 0 { e.txrdy = true; } }
            0x16 => { if v & 0x10 != 0 || v & 1 == 0 { e.rx.clear(); e.rxrdy = false; } e.rxbits = v & 0xA800; }
            0x10 => e.txmaxp = v, 0x14 => e.rxmaxp = v,
            _ => { self.regs.insert((o, n), v); }
        }
        self.tick(now);
    }

    // ---- the computer
    fn fail(&mut self, what: &str) { self.errors += 1; if self.errors <= 50 { eprintln!("usb host: {what} at step {}", self.step); } }
    fn next(&mut self, now: u64) { self.step += 1; self.h = H::Delay(now + 5000, Next::Step); }
    fn done(&mut self, now: u64) { self.h = H::Delay(now + 3000, Next::StatusDone); }
    pub fn tick(&mut self, now: u64) {
        if !(self.cable && self.pullup()) { if self.h != H::Detached { self.h = H::Detached; } return; }
        loop {
            let before = self.h;
            let c = &mut self.c0;
            match self.h {
                H::Detached => { self.step = 0; self.h = H::Delay(now + 20000, Next::Step); }
                H::Delay(t, _) if now < t => return,
                H::Delay(_, Next::StatusDone) => {
                    c.dataend = false; self.intsrc |= 1;
                    if self.step == 3 { self.host_addr = 7; }
                    self.next(now);
                }
                H::Delay(_, Next::Reset) => { self.step += 1; self.h = H::Delay(now, Next::Step); }
                H::Delay(_, Next::Step) => {
                    if self.step >= STEPS.len() { self.h = H::Configured; continue; }
                    if STEPS[self.step].0.is_empty() {
                        self.faddr = 0; self.host_addr = 0; self.c0 = Ep0::default(); self.intsrc |= 1 << 18;
                        self.h = H::Delay(now + 20000, Next::Reset); continue;
                    }
                    if self.faddr != self.host_addr { self.fail("no response"); self.next(now); continue; }
                    self.deadline = now + 40_000_000; self.h = H::WaitFree;
                }
                H::WaitFree if !c.rx => {
                    let (s, _) = STEPS[self.step];
                    c.dataend = false; c.sendstall = false; c.tx = false; c.txb.clear(); c.rxb = s.iter().copied().collect(); c.rx = true;
                    self.intsrc |= 1; self.got = 0;
                    self.h = if s[6] == 0 { H::NoData } else if s[0] & 0x80 != 0 { H::In } else { H::OutSetup };
                }
                H::In | H::OutSetup | H::OutData | H::NoData if c.sendstall => { c.sendstall = false; c.sentstall = true; self.intsrc |= 1; self.next(now); }
                H::In if c.tx => {
                    let n = c.txb.len(); c.txb.clear(); c.tx = false; self.got += n;
                    if n < 64 || self.got >= STEPS[self.step].0[6] as usize { self.done(now); } else { self.intsrc |= 1; }
                }
                H::OutSetup if !c.rx => { c.rxb = STEPS[self.step].1.iter().copied().collect(); c.rx = true; self.intsrc |= 1; self.h = H::OutData; }
                H::OutData | H::NoData if !c.rx && c.dataend => self.done(now),
                H::Configured => { self.bulk(); return; }
                _ => if now > self.deadline { self.fail("timeout"); self.next(now); },
            }
            if self.h == before { return; }
        }
    }
    fn bulk(&mut self) {
        let e = &mut self.ep[2];
        if !e.rxrdy && !self.console_in.is_empty() {
            let n = self.console_in.len().min(64); e.rx = self.console_in.drain(..n).collect(); e.rxrdy = true; self.intsrc |= 1 << 10;
        }
        let e = &mut self.ep[1];
        if e.txrdy { self.console_out.extend(e.tx.drain(..)); e.txrdy = false; self.intsrc |= 1 << 1; }
    }
}
