//! An R8 with its card: power, reset, and starting an app the way the launcher in the flash does.
use crate::{board::Board, cpu::Cpu, sd::Sd};
use std::fs::{File, OpenOptions};

pub struct Machine { pub cpu: Cpu, app: Option<String>, pub on: bool }

fn word(d: &[u8], o: usize) -> u32 { u32::from_le_bytes(d[o..o + 4].try_into().unwrap()) }
fn crc32(d: &[u8]) -> u32 { !d.iter().fold(!0u32, |c, &b| (0..8).fold(c ^ b as u32, |c, _| c >> 1 ^ (0xEDB8_8320 & (c & 1).wrapping_neg()))) }

impl Machine {
    /// app: start this file (a RUN APP image); None: A:\APP.BIN on the card, as RUN APP does
    pub fn new(card: Option<String>, app: Option<String>, scale: u64) -> Self {
        let file = card.map(|p| OpenOptions::new().read(true).write(true).open(&p).unwrap_or_else(|e| panic!("card image {p}: {e}")));
        let mut m = Machine { cpu: Cpu::new(Board::new(Sd::new(file), scale)), app, on: false };
        m.power_on(); m
    }
    /// Power-on or chip reset: RAM contents are lost, the card and the fader positions stay.
    pub fn power_on(&mut self) {
        let old = std::mem::replace(&mut self.cpu, Cpu::new(Board::new(Sd::new(None), 1)));
        let b = old.board; let (scale, file) = (b.scale, b.sd.into_file());
        self.cpu.board = Board::new(Sd::new(file), scale);
        let new = &mut self.cpu.board;
        new.faders = b.faders; new.panel_gen = b.panel_gen + 1; new.lcd_gen = b.lcd_gen + 1;
        new.ext = b.ext; new.ext.insert(0xB0, 1 << 12);          // the power switch is on
        self.on = true;
        let data = match &self.app { Some(p) => std::fs::read(p).map_err(|e| format!("{p}: {e}")), None => self.card_app() };
        if let Err(e) = data.and_then(|d| self.load(&d)) { self.cpu.fault = Some(e); }
    }
    /// what the launcher does (cbuild/launcher/launch.c): check the header and CRC, copy to L2 (and DDR), jump
    fn load(&mut self, d: &[u8]) -> Result<(), String> {
        if d.len() < 36 || word(d, 0) != 0x5041_3852 { return Err("not an R8 app".into()); }
        let (ver, load, len, entry, crc, nseg) = (word(d, 4), word(d, 8), word(d, 12) as usize, word(d, 16), word(d, 20), word(d, 28));
        if d.len() < 32 + len || crc32(if ver == 2 { &d[32..] } else { &d[32..32 + len] }) != crc { return Err("app file: bad length or CRC".into()); }
        self.cpu.poke(load, &d[32..32 + len]);
        let mut o = 32 + len;
        for _ in 0..if ver == 2 { nseg } else { 0 } { let (a, n) = (word(d, o), word(d, o + 4) as usize); self.cpu.poke(a, &d[o + 8..o + 8 + n]); o += 8 + n; }
        self.cpu.pc = entry; self.cpu.r[35] = 0xcafe_0000;
        Ok(())
    }
    fn card_app(&mut self) -> Result<Vec<u8>, String> {
        let sd = std::mem::replace(&mut self.cpu.board.sd, Sd::new(None)); let f = sd.into_file();
        let r = f.as_ref().ok_or("no card image".to_string()).and_then(read_app_bin);
        self.cpu.board.sd = Sd::new(f); r
    }
    /// Run up to a cycle count. False: stopped (off, or faulted).
    pub fn advance(&mut self, to: u64) -> bool {
        if !self.on || self.cpu.fault.is_some() { return false; }
        self.cpu.run(to);
        let now = self.cpu.cycle; let b = &mut self.cpu.board;
        b.settle(now); b.usb.tick(now);
        if b.off { self.on = false; b.leds = [0; 8]; b.pads = 0; b.panel_gen += 1; return false; }
        if b.reset { self.power_on(); }                          // the real R8 restarts into Zoom's firmware; here, into APP.BIN
        self.cpu.fault.is_none()
    }
}

/// A:\APP.BIN from a FAT32 image (root directory only)
fn read_app_bin(f: &File) -> Result<Vec<u8>, String> {
    use std::os::unix::fs::FileExt;
    let rd = |lba: u64, n: usize| { let mut b = vec![0; n * 512]; f.read_exact_at(&mut b, lba * 512).map(|_| b).map_err(|e| format!("card image: {e}")) };
    let part = word(&rd(0, 1)?, 0x1C6) as u64; let b = rd(part, 1)?;
    let (spc, res, fatsz) = (b[13] as usize, u16::from_le_bytes([b[14], b[15]]) as u64, word(&b, 36) as u64);
    let data = part + res + b[16] as u64 * fatsz;
    let chain = |mut c: u32| -> Result<Vec<u8>, String> {
        let mut out = vec![];
        while (2..0x0FFF_FFF8).contains(&c) { out.extend(rd(data + (c as u64 - 2) * spc as u64, spc)?); c = word(&rd(part + res + c as u64 / 128, 1)?, c as usize % 128 * 4) & 0x0FFF_FFFF; }
        Ok(out)
    };
    for e in chain(word(&b, 44))?.chunks(32) {
        if &e[..11] == b"APP     BIN" {
            let mut d = chain((u16::from_le_bytes([e[20], e[21]]) as u32) << 16 | u16::from_le_bytes([e[26], e[27]]) as u32)?;
            d.truncate(word(e, 28) as usize); return Ok(d);
        }
    }
    Err("no APP.BIN on the card".into())
}
