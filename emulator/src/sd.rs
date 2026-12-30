//! MMCSD1 and an SDHC card backed by an image file. Behaviour as tools/r8sd.py, including the controller's fault of
//! dropping a byte in transfers of 4 KB and more when DMATRIG is missing.
use std::{collections::VecDeque, fs::File, os::unix::fs::FileExt};

#[derive(Clone, Copy, PartialEq, Debug)]
enum S { Idle, Ready, Ident, Stby, Tran, Data, Rcv, Prg }
pub struct Sd {
    file: Option<File>, blocks: u32, r: [u32; 64], st: u32, rsp: [u32; 4],
    fifo: VecDeque<u8>, pending: Vec<u8>, pos: usize,
    state: S, app: bool, acmd41: u32, width: u32, prg: u32,
    wfifo: VecDeque<u8>, w_left: u32, w_buf: Vec<u8>, w_lba: u32, w_count: u32, w_dmatrig: bool, multi: bool,
    errors: u32,
}
const RCA: u32 = 0x1234;
impl Sd {
    pub fn new(file: Option<File>) -> Self {
        let blocks = file.as_ref().map_or(0, |f| (f.metadata().unwrap().len() / 512) as u32);
        Sd { file, blocks, r: [0; 64], st: 0, rsp: [0; 4], fifo: VecDeque::new(), pending: vec![], pos: 0, state: S::Idle, app: false, acmd41: 0,
            width: 1, prg: 0, wfifo: VecDeque::new(), w_left: 0, w_buf: vec![], w_lba: 0, w_count: 0, w_dmatrig: false, multi: false, errors: 0 }
    }
    pub fn into_file(self) -> Option<File> { self.file }
    fn reg(&self, o: u32) -> u32 { self.r[o as usize / 4 & 63] }
    fn err(&mut self, e: String) { self.errors += 1; if self.errors <= 50 { eprintln!("sd: {e}"); } }
    fn feed(&mut self) {
        while self.pos < self.pending.len() && self.fifo.len() < 64 {
            let before = self.fifo.len(); let e = (self.pos + 32).min(self.pending.len());
            self.fifo.extend(&self.pending[self.pos..e]); self.pos = e;
            if before < 32 && self.fifo.len() >= 32 { self.st |= 1 << 10; }
            if self.pos == self.pending.len() { self.st |= 1; }
        }
    }
    fn wfeed(&mut self) {
        if self.state != S::Rcv || self.w_left == 0 { return; }
        for _ in 0..self.wfifo.len().min(32) {
            let b = self.wfifo.pop_front().unwrap();
            if self.w_count == 4095 && !self.w_dmatrig { self.wbyte(0); }
            self.wbyte(b);
        }
    }
    fn wbyte(&mut self, b: u8) {
        self.w_count += 1;
        if self.w_left == 0 { return; }
        self.w_buf.push(b);
        if self.w_buf.len() < 512 { return; }
        if let Some(f) = &self.file { if let Err(e) = f.write_all_at(&self.w_buf, self.w_lba as u64 * 512) { self.st |= 1 << 5; let m = format!("image write: {e}"); self.err(m); } }
        self.w_buf.clear(); self.w_lba += 1; self.w_left -= 1;
        if self.w_left == 0 { self.st |= 1; if !self.multi { self.state = S::Prg; self.prg = 3; } }
    }
    pub fn read(&mut self, o: u32) -> u32 {
        match o {
            0x08 => { self.feed(); self.wfeed(); std::mem::take(&mut self.st) }
            0x0C => { self.feed(); self.wfeed(); let n = if self.reg(0x74) & 2 != 0 { self.wfifo.len() } else { self.fifo.len() };
                (n == 0) as u32 * 32 | (n >= 64) as u32 * 64 | 16 }
            0x28 => { let mut b = [0; 4]; for x in &mut b { *x = self.fifo.pop_front().unwrap_or(0); } self.feed(); u32::from_le_bytes(b) }
            0x38..=0x44 => self.rsp[(o as usize - 0x38) / 4],
            _ => self.reg(o),
        }
    }
    pub fn write(&mut self, o: u32, v: u32) {
        self.r[o as usize / 4 & 63] = v;
        match o {
            0x74 if v & 1 == 1 => { self.fifo.clear(); self.pending.clear(); self.pos = 0; self.wfifo.clear(); }
            0x2C => { self.wfifo.extend(v.to_le_bytes()); if self.wfifo.len() > 64 { self.wfifo.truncate(64); self.err("write FIFO overflow".into()); } }
            0x30 => self.command(v),
            _ => {}
        }
    }
    fn load(&mut self, n: u32, count: u32) {
        self.pending = vec![0; count as usize * 512]; self.pos = 0;
        if let Some(f) = &self.file { let _ = f.read_exact_at(&mut self.pending, n as u64 * 512); }
    }
    fn command(&mut self, v: u32) {
        let (c, arg) = (v & 63, self.reg(0x34)); let app = std::mem::take(&mut self.app);
        let clk = self.reg(0x04); let hz = if clk & 0x100 != 0 { 180_000_000 / (2 * ((clk & 0xFF) + 1)) } else { 0 };
        if hz == 0 || hz > 25_000_000 || (matches!(self.state, S::Idle | S::Ready | S::Ident) && hz > 400_000) { self.err(format!("CMD{c} at {hz} Hz in {:?}", self.state)); }
        if self.file.is_none() { self.st |= 1 << 4; return; }
        let status = (self.state as u32) << 9 | (app as u32) << 5 | ((self.state == S::Tran) as u32) << 8;
        let r48 = [0, 0, 0, status]; let ok = 4 | if v & 1 << 8 != 0 { 2 } else { 0 };
        let split = |x: u128| [x as u32, (x >> 32) as u32, (x >> 64) as u32, (x >> 96) as u32];
        let nb = self.reg(0x20);
        match (c, self.state) {
            (0, _) => { self.state = S::Idle; self.width = 1; self.acmd41 = 0; }
            (8, S::Idle) => self.rsp = [0, 0, 0, arg & 0xFFF],
            (55, _) => { self.app = true; self.rsp = [0, 0, 0, status | 32]; }
            (41, _) if app => {
                self.acmd41 += 1; let ready = self.acmd41 >= 3; if ready { self.state = S::Ready; }
                self.rsp = [0, 0, 0, 0x00FF_8000 | if ready { 0x8000_0000 | arg & 0x4000_0000 } else { 0 }];
            }
            (2, S::Ready) => { self.state = S::Ident; self.rsp = split(0x03 << 120 | 0x5344 << 104 | 0x53_5533_3247u128 << 64 | 0x80 << 56 | 0x1234_5678 << 24 | 0x0123 << 8 | 1); }
            (3, S::Ident | S::Stby) => { self.state = S::Stby; self.rsp = [0, 0, 0, RCA << 16 | 0x500]; }
            (9, S::Stby) if arg >> 16 == RCA => self.rsp = split(1 << 126 | ((self.blocks / 1024 - 1) as u128) << 48 | 0x0E << 112),
            (7, S::Stby) if arg >> 16 == RCA => { self.state = S::Tran; self.rsp = r48; }
            (6, S::Tran) if app => { self.width = if arg == 2 { 4 } else { 1 }; self.rsp = r48; }
            (16, S::Tran) => self.rsp = r48,
            (13, _) => { self.rsp = r48; if self.state == S::Prg { self.prg = self.prg.saturating_sub(1); if self.prg == 0 { self.state = S::Tran; } } }
            (12, S::Data) => { self.pending.clear(); self.pos = 0; self.rsp = r48; self.state = S::Tran; }
            (12, _) => { self.rsp = r48; self.state = S::Prg; self.prg = 3; self.w_left = 0; }
            (24 | 25, S::Tran) => {
                if v & 1 << 15 != 0 { self.wfifo.clear(); }
                self.rsp = r48; self.state = S::Rcv; self.multi = c == 25; self.w_lba = arg; self.w_left = nb.max(1);
                self.w_buf.clear(); self.w_count = 0; self.w_dmatrig = v & 1 << 16 != 0;
                if arg + nb > self.blocks { self.err(format!("write past the card: {arg}+{nb}")); }
                self.st |= ok; self.wfeed(); return;
            }
            (17 | 18, S::Tran) => {
                let n = if c == 17 { 1 } else { nb };
                if arg + n > self.blocks { self.st |= 1 << 3; return; }
                let w = if self.reg(0) & 4 != 0 { 4 } else { 1 };
                if w != self.width { self.st |= 1 << 6 | ok; self.err(format!("bus width card {} controller {w}", self.width)); return; }
                self.rsp = r48; self.st |= ok; self.load(arg, n);
                if c == 18 { self.state = S::Data; if n >= 8 && v & 1 << 16 == 0 { self.pending.remove(4094); } }
                self.feed(); return;
            }
            _ => { self.st |= 1 << 4; self.err(format!("unexpected {}CMD{c} in {:?}", if app { "A" } else { "" }, self.state)); return; }
        }
        self.st |= ok;
    }
}
