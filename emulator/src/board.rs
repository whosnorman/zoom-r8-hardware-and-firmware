//! The R8 around the DSP, at register level: PSC, GPIO, the ST7565 LCD on SPI1, the panel processor on UART2, McASP0
//! with its FIFOs, timer 1 and the interrupt mux, the clock chip on I2C0. Behaviour as tools/r8board.py.
use crate::{sd::Sd, usb::Usb};
use std::collections::{HashMap, VecDeque};

pub struct Board {
    pub scale: u64, hz: f64,                        // scale k: TSCL runs k times fast (tests only)
    pub ifr: u32, pub next_event: f64,
    pub flush: bool,                                // L1PINV written: discard decoded code
    pub stop: bool,                                 // chip reset or power-off: stop running
    pub reset: bool, pub off: bool,
    pub sd: Sd, pub usb: Usb,
    // GPIO, by register offset
    gpio: HashMap<u32, u32>, pub ext: HashMap<u32, u32>,
    // LCD
    pub lcd: [u8; 1024], page: usize, col: usize, pub lcd_gen: u64, contrast_next: bool, pub contrast: u8,
    // panel
    rx: VecDeque<(u64, u8)>, rx_free: u64, tx: Vec<u8>, pub leds: [u8; 8], pub pads: u8, pub faders: [u8; 9], pub panel_gen: u64,
    // audio
    pub fs: u32, gbl: u32, mc: HashMap<u32, u32>,
    start: Option<f64>, slots: u64, fifo: VecDeque<u32>, xbuf: Option<u32>, wfifoctl: u32, tx_flags: u32,
    tx_underran: bool, tx_stuck: bool,
    pub out: Vec<i16>, left: i16, pub underruns: u64,
    rx_start: Option<f64>, rx_last: i64, rx_flags: u32, rfifo: VecDeque<u32>, rfifoctl: u32, rfifo_next: Option<i64>,
    pub line_in: VecDeque<[i16; 2]>, in_now: [i16; 2],
    // timer 1, interrupt mux, I2C, PSC
    tmr: HashMap<u32, u32>, tmr_next: f64, intmux: [u32; 3],
    i2c: HashMap<u32, u32>, i2c_st: u32, i2c_cur: Option<Vec<u8>>, i2c_stp: bool, i2c_busy: u64,
    mdctl: HashMap<u32, u32>,
}

const FIFO_ON: u32 = 1 << 16;

impl Board {
    pub fn new(sd: Sd, scale: u64) -> Self {
        let mut gpio = HashMap::new();
        for (o, d, out) in [(0x10, 0x07BC_FC80, 0x0040_0000), (0x38, 0x2400, 0x4000), (0x60, 0, 0), (0x88, 0x001E_4C3F, 0xE1C1_0000), (0xB0, 0xFFFF_FCE1, 0x300)] {
            gpio.insert(o, d); gpio.insert(o + 4, out);              // as the stock firmware leaves them
        }
        // inputs: board straps; GP6[0] TEMPO key up, GP6[1] on USB power; GP8[12] power switch on
        let ext = HashMap::from([(0x10, 1 << 7 | 1 << 20 | 1 << 21), (0x88, 3), (0xB0, 1 << 12)]);
        Board {
            scale, hz: 360e6 / scale as f64, ifr: 0, next_event: f64::INFINITY, flush: false, stop: false, reset: false, off: false,
            sd, usb: Usb::new(), gpio, ext,
            lcd: [0; 1024], page: 0, col: 0, lcd_gen: 0, contrast_next: false, contrast: 0x12,
            rx: VecDeque::new(), rx_free: 0, tx: vec![], leds: [0; 8], pads: 0, faders: [0; 9], panel_gen: 0,
            fs: 44100, gbl: 0, mc: HashMap::new(), start: None, slots: 0, fifo: VecDeque::new(), xbuf: None, wfifoctl: 0x1004,
            tx_flags: 0, tx_underran: false, tx_stuck: false, out: vec![], left: 0, underruns: 0,
            rx_start: None, rx_last: -1, rx_flags: 0, rfifo: VecDeque::new(), rfifoctl: 0x1004, rfifo_next: None,
            line_in: VecDeque::new(), in_now: [0; 2],
            tmr: HashMap::from([(0x20, 0), (0x24, 5), (0x18, 0x5DC0)]), tmr_next: f64::INFINITY,
            intmux: [0x0806_0545, 0x0B5B_0944, 0x280E_0D0C],
            i2c: HashMap::from([(0x24, 0x4220)]), i2c_st: 0x20, i2c_cur: None, i2c_stp: false, i2c_busy: 0, mdctl: HashMap::new(),
        }
    }

    /// None: not a modelled peripheral (the caller treats the address as plain memory)
    pub fn read(&mut self, a: u32, n: u32, now: u64) -> Option<u32> {
        let o = a & 0xfff;
        Some(match a >> 12 {
            0x01C10 | 0x01E27 => match o { 0x800..=0x8FF => *self.mdctl.get(&(a + 0x200)).unwrap_or(&3), 0xA00..=0xAFF => *self.mdctl.get(&a).unwrap_or(&3), _ => 0 },
            0x01C14 => if o == 0x184 { self.usb.cfgchip2() } else { 0 },
            0x01E26 => self.gpio_read(o),
            0x01F0E => 0,
            0x01D0D => { let ready = self.rx.front().is_some_and(|x| x.0 <= now);
                match o { 0x14 => 0x60 | ready as u32, 0 if ready => self.rx.pop_front().unwrap().1 as u32, _ => 0 } }
            0x01D00 | 0x01D01 => self.mcasp_read(a & 0x1fff, now),
            0x01D02 => { self.rfifo_fill(now); self.rfifo.pop_front().unwrap_or(0) }
            0x01C21 => *self.tmr.get(&o).unwrap_or(&0),
            0x01800 => match o { 0x104 | 0x108 | 0x10C => self.intmux[(o as usize - 0x104) / 4], _ => 0 },
            0x01845 => 0,
            0x01C22 => match o {
                0x08 => 0x10 | self.i2c_st,
                0x24 => self.i2c.get(&o).unwrap_or(&0) | if now < self.i2c_busy { 0x800 } else { 0 },
                _ => *self.i2c.get(&o).unwrap_or(&0) },
            0x01E1B => self.sd.read(o),
            0x01E00 => self.usb.read(o, n, now),
            _ => return None,
        })
    }
    pub fn write(&mut self, a: u32, n: u32, v: u32, now: u64) -> bool {
        let o = a & 0xfff;
        match a >> 12 {
            0x01C10 | 0x01E27 => if (0xA00..0xB00).contains(&o) { self.mdctl.insert(a, v & 0x1F); },
            0x01C14 => if o == 0x184 { self.usb.set_cfgchip2(v, now); },
            0x01E26 => self.gpio_write(o, v),
            0x01F0E => if o == 0x3C { self.spi(v as u8); },
            0x01D0D => if o == 0 { self.panel_cmd(v as u8, now); },
            0x01D00 | 0x01D01 => self.mcasp_write(a & 0x1fff, v, now),
            0x01D02 => { self.fifo_drain(now); if self.fifo.len() < 64 { self.fifo.push_back(v); } }
            0x01C21 => self.timer_write(o, v, now),
            0x01800 => if let 0x104 | 0x108 | 0x10C = o { self.intmux[(o as usize - 0x104) / 4] = v; },
            0x01845 => if o == 0x028 && v & 1 == 1 { self.flush = true; },
            0x01C22 => self.i2c_write(o, v, now),
            0x01E1B => self.sd.write(o, v),
            0x01E00 => self.usb.write(o, n, v, now),
            _ => return false,
        }
        true
    }

    // ---- GPIO (register pairs per two banks: DIR, OUT, SET, CLR, IN)
    fn pair(o: u32) -> u32 { if o >= 0x10 { (o - 0x10) / 0x28 * 0x28 + 0x10 } else { o } }
    fn gpio_read(&self, o: u32) -> u32 {
        let p = Self::pair(o); let g = |o| *self.gpio.get(&o).unwrap_or(&0);
        if o - p != 0x10 { return g(o); }
        let d = *self.gpio.get(&p).unwrap_or(&u32::MAX);
        g(p + 4) & !d | self.ext.get(&p).unwrap_or(&0) & d
    }
    fn gpio_write(&mut self, o: u32, v: u32) {
        let p = Self::pair(o); let out = *self.gpio.get(&(p + 4)).unwrap_or(&0);
        match o - p { 8 => self.gpio.insert(p + 4, out | v), 12 => self.gpio.insert(p + 4, out & !v), _ => self.gpio.insert(o, v) };
        if p == 0x88 {
            if (out ^ self.gpio[&0x8C]) & 0x1A00_0000 != 0 { self.panel_gen += 1; }
            if !self.pin(0x88, 16) { self.off = true; self.stop = true; }      // GP7[0] holds the power on
        }
    }
    pub fn pin(&self, pair: u32, bit: u32) -> bool { self.gpio.get(&(pair + 4)).unwrap_or(&0) >> bit & 1 == 1 }
    /// TEMPO, PEAK 1, PEAK 2 LEDs (GP7[9], GP7[11], GP7[12])
    pub fn gpio_leds(&self) -> u8 { self.pin(0x88, 25) as u8 | (self.pin(0x88, 27) as u8) << 1 | (self.pin(0x88, 28) as u8) << 2 }

    // ---- LCD: CS = GP2[14], A0 = GP8[9]
    fn spi(&mut self, b: u8) {
        if self.pin(0x38, 14) { return; }
        if self.pin(0xB0, 9) {
            if self.col < 128 { let c = &mut self.lcd[self.page * 128 + self.col]; if *c != b { *c = b; self.lcd_gen += 1; } }
            self.col += 1;
        } else if self.contrast_next { self.contrast_next = false; self.contrast = b & 63; self.lcd_gen += 1; }
        else { match b >> 4 { 0xB => self.page = b as usize & 7, 1 => self.col = self.col & 15 | (b as usize & 15) << 4, 0 => self.col = self.col & 0xF0 | b as usize & 15, _ => self.contrast_next = b == 0x81 } }
    }

    // ---- panel processor
    fn panel_cmd(&mut self, b: u8, now: u64) {
        if self.tx.is_empty() && b < 0x80 { return; }
        self.tx.push(b);
        if b != 0xF7 { if self.tx.len() > 64 { self.tx.clear(); } return; }
        let m = std::mem::take(&mut self.tx);
        match m[..] {
            [0x9E, 1, 0, _] => {                                      // snapshot: every fader, about 6 ms later
                let t = now + (0.006 * self.hz) as u64;
                let mut d = vec![0xE0, 0, 0, 0, 0, 0, 0, 0, 0, 127, 0, 101]; d.extend(self.faders); d.extend([1, 120]);
                self.queue(t, &d);
            }
            [0x88, 1, 8, ..] if m.len() == 12 => { self.leds.copy_from_slice(&m[3..11]); self.panel_gen += 1; }
            [0xA6, 1, 2, hi, lo, _] => { self.pads = hi << 4 | lo & 15; self.panel_gen += 1; }
            _ => {}
        }
    }
    fn queue(&mut self, at: u64, d: &[u8]) {
        let per = (self.hz / 16000.0) as u64; let mut t = at.max(self.rx_free);
        for &b in d { self.rx.push_back((t, b)); t += per; }
        self.rx_free = t;
    }
    pub fn panel_send(&mut self, d: &[u8], now: u64) { self.queue(now, d); }

    // ---- timer 1 (the apps' audio interrupt; as a watchdog, the chip reset) and INTMUX
    fn period(&self) -> f64 { (*self.tmr.get(&0x18).unwrap_or(&0) as f64 + 1.0) * self.hz / 24e6 }
    fn timer_write(&mut self, o: u32, v: u32, now: u64) {
        let t = |s: &Self, o| *s.tmr.get(&o).unwrap_or(&0);
        if o == 0x28 && v == 0xDA7E_4000 && t(self, 0x28) == 0xA5C6_4000 && t(self, 0x24) >> 2 & 3 == 2 { self.reset = true; self.stop = true; }
        self.tmr.insert(o, v);
        if o == 0x20 {
            self.tmr_next = if v >> 6 & 3 == 2 && t(self, 0x24) & 1 == 1 { now as f64 + self.period() } else { f64::INFINITY };
            self.next_event = self.tmr_next;
        }
    }
    pub fn event(&mut self) {
        for (k, m) in self.intmux.iter().enumerate() { for b in 0..4 { if m >> (8 * b) & 0x7F == 40 { self.ifr |= 1 << (4 + 4 * k + b); } } }
        self.tmr_next += self.period(); self.next_event = self.tmr_next;
    }

    // ---- I2C0: the audio clock chip at 0x54
    fn i2c_write(&mut self, o: u32, v: u32, now: u64) {
        match o {
            0x08 => self.i2c_st &= !v,
            0x20 if self.i2c_cur.is_some() => {
                let c = self.i2c_cur.as_mut().unwrap(); c.push(v as u8);
                if c.len() - 1 >= *self.i2c.get(&0x14).unwrap_or(&0) as usize && self.i2c_stp { self.i2c_stop(now); }
            }
            0x24 => {
                if v & 0x2000 != 0 && now < self.i2c_busy { self.i2c_cur = None; self.i2c.insert(o, v & !0x0C00); return; }
                if v & 0x2000 != 0 {
                    let sar = *self.i2c.get(&0x1C).unwrap_or(&0); self.i2c_cur = Some(vec![sar as u8]); self.i2c_stp = v & 0x800 != 0;
                    self.i2c_st &= !0x20; if sar != 0x54 { self.i2c_st |= 2; }
                } else if v & 0x800 != 0 && self.i2c_cur.is_some() { self.i2c_stop(now); }
                self.i2c.insert(o, v & !0x2800);
            }
            _ => { self.i2c.insert(o, v); }
        }
    }
    fn i2c_stop(&mut self, now: u64) {
        let c = self.i2c_cur.take().unwrap(); self.i2c_st |= 0x20; self.i2c_busy = now + 3600;
        if self.i2c_st & 2 == 0 && c.len() == 13 && c[1] == 0xF5 {
            let fs = if c[9] == 0x47 { 48000 } else { 44100 };
            if fs != self.fs {                                          // keep slot numbers continuous across the change
                self.fifo_drain(now); self.rfifo_fill(now);
                let t = now as f64; let old = self.slot(); self.fs = fs; let k = self.slot() / old;
                self.start = self.start.map(|s| t - (t - s) * k); self.rx_start = self.rx_start.map(|s| t - (t - s) * k);
            }
        }
    }

    // ---- McASP0. A slot goes out every slot() cycles from XFRST. The viewer hears serializer 2, the headphones
    fn slot(&self) -> f64 { self.hz / (self.fs as f64 * 2.0) }
    fn emit(&mut self, hp: u32) {
        let v = (hp >> 16) as i16;
        if self.slots & 1 == 0 { self.left = v; } else if self.out.len() < 1 << 20 { self.out.push(self.left); self.out.push(v); }
        self.slots += 1;
    }
    fn missed(&mut self) { self.underruns += 1; self.tx_flags |= 1; self.emit(0); }
    fn wfifo_on(&self) -> bool { self.wfifoctl & FIFO_ON != 0 }
    fn tx_on(&self) -> bool { self.gbl & 1 << 12 != 0 }
    fn fifo_drain(&mut self, now: u64) {
        if !(self.wfifo_on() && self.tx_on()) { return; }
        let due = ((now as f64 - self.start.unwrap()) / self.slot()) as u64 + 1;
        let stalled = self.mc.get(&0xCC).unwrap_or(&0) & 1 == 1; let nd = (self.wfifoctl & 0xFF).max(1);
        while self.slots < due {
            if stalled { self.missed(); continue; }
            if self.xbuf.is_none() { self.xbuf = self.group(nd); }
            match self.xbuf.take() { Some(v) => { self.xbuf = self.group(nd); self.emit(v); } None => self.missed() }
        }
    }
    /// one slot from the FIFO: a word for each of the nd serializers, headphones first
    fn group(&mut self, nd: u32) -> Option<u32> {
        if self.fifo.len() < nd as usize { return None; }
        self.fifo.drain(..nd as usize).next()
    }
    fn tx_check(&mut self, now: u64) {                              // without the FIFO: slots nobody wrote in time
        if self.tx_stuck { return; }
        let due = self.start.unwrap() + self.slots as f64 * self.slot(); let late = now as f64 - due;
        if late > self.slot() { for _ in 0..(late / self.slot()) as u64 { self.missed(); } self.tx_underran = true; }
    }
    fn rx_on(&self) -> bool { self.gbl & 1 << 4 != 0 && self.rx_start.is_some() }
    fn rx_latest(&self, now: u64) -> i64 { ((now as f64 - self.rx_start.unwrap()) / self.slot()).floor() as i64 - 1 }
    fn sample_in(&mut self, k: i64) -> u32 {
        if k & 1 == 0 { self.in_now = self.line_in.pop_front().unwrap_or([0; 2]); }
        (self.in_now[(k & 1) as usize] as i32 as u32) << 16
    }
    fn rfifo_on(&self) -> bool { self.rfifoctl & FIFO_ON != 0 }
    fn rfifo_sync(&mut self, now: u64) { let k = if self.rx_on() { self.rx_latest(now) + 1 } else { 0 }; self.rfifo_next = Some(k + (k & 1)); }
    fn rfifo_fill(&mut self, now: u64) {
        if !(self.rfifo_on() && self.rx_on()) { return; }
        let (Some(mut n), k) = (self.rfifo_next, self.rx_latest(now)) else { return };
        while n <= k { let v = self.sample_in(n); if self.rfifo.len() < 64 { self.rfifo.push_back(v); } else { self.rx_flags |= 1; } n += 1; }
        self.rfifo_next = Some(n); self.rx_last = k;
    }
    fn rx_check(&mut self, now: u64) { let k = self.rx_latest(now); if k >= self.rx_last + 2 { self.rx_flags |= 1; self.rx_last = k - 1; } }
    fn mcasp_read(&mut self, o: u32, now: u64) -> u32 {
        match o {
            0x044 | 0x060 | 0x0A0 => self.gbl,
            0x080 if self.rfifo_on() => { self.rfifo_fill(now); self.rx_flags | if self.rx_on() && (self.rx_latest(now) + 1) % 2 == 0 { 8 } else { 0 } }
            0x080 => {
                if !self.rx_on() { return 0; }
                self.rx_check(now); let k = self.rx_latest(now);
                self.rx_flags | if k > self.rx_last { 0x20 } else { 0 } | if (k + 1) % 2 == 0 { 8 } else { 0 }
            }
            0x101C => { self.rfifo_fill(now); self.rfifo.len() as u32 }
            0x1018 => self.rfifoctl,
            0x204 => { if !self.rx_on() { return 0; } self.rx_check(now); let k = self.rx_latest(now); self.rx_last = k; if k >= 0 { self.sample_in(k) } else { 0 } }
            0x1014 => { self.fifo_drain(now); self.fifo.len() as u32 }
            0x1010 => self.wfifoctl,
            0x0C0 if self.wfifo_on() => { self.fifo_drain(now); self.tx_flags | if self.slots > 0 && (self.slots - 1) % 2 == 0 { 8 } else { 0 } }
            0x0C0 => {
                if !self.tx_on() { return 0; }
                self.tx_check(now);
                if self.tx_stuck { return 0x50 | self.tx_flags; }
                let due = self.start.unwrap() + self.slots as f64 * self.slot();
                self.tx_flags | if now as f64 >= due { 0x20 } else { 0 } | if self.slots % 2 == 1 { 8 } else { 0 }
            }
            _ => *self.mc.get(&o).unwrap_or(&0),
        }
    }
    fn mcasp_write(&mut self, o: u32, v: u32, now: u64) {
        match o {
            0x044 => self.gbl = v,
            0x1018 => {
                self.rfifo_fill(now); let was = self.rfifo_on(); self.rfifoctl = v;
                if v & FIFO_ON == 0 { self.rfifo.clear(); } else if !was { self.rfifo_sync(now); }
            }
            0x080 => { if self.rfifo_on() { self.rfifo_fill(now); } else if self.rx_on() { self.rx_check(now); } self.rx_flags &= !(v & 0x107); }
            0x1010 => { self.fifo_drain(now); self.wfifoctl = v; if v & FIFO_ON == 0 { self.fifo.clear(); self.xbuf = None; } }
            0x0C0 => { if self.wfifo_on() { self.fifo_drain(now); } else if self.tx_on() { self.tx_check(now); } self.tx_flags &= !(v & 0x107); }
            0x060 => {
                let rose = v & 0x10 != 0 && self.gbl & 0x10 == 0;
                self.gbl = self.gbl & !0x1F | v & 0x1F;
                if v & 0x10 != 0 && self.rx_start.is_none() { self.rx_start = Some(now as f64); }
                if rose && self.rfifo_on() { self.rfifo_sync(now); }
            }
            0x0A0 => {
                self.fifo_drain(now);
                let was = self.gbl & 1 << 12 != 0; self.gbl = self.gbl & !0x1F00 | v & 0x1F00;
                if v & 1 << 12 == 0 { return; }
                match self.start {
                    None => self.start = Some(now as f64),
                    Some(s) if !was => {                               // restart on the next frame; the gap went out empty
                        let mut k = ((now as f64 - s) / self.slot()).ceil() as u64; k += k & 1;
                        while self.slots < k { self.emit(0); }
                        self.tx_stuck = false; self.tx_underran = false;
                    }
                    _ => {}
                }
            }
            0x208 | 0x210 => {
                if !self.tx_on() { return; }
                self.tx_check(now);
                if self.tx_stuck { return; }
                if self.tx_underran { self.tx_stuck = true; return; }     // the write after an underrun stalls the transmitter
                if o == 0x208 { self.emit(v); }
            }
            _ => { self.mc.insert(o, v); }
        }
    }
    /// audio due by now, whether or not the software has looked at the McASP since
    pub fn settle(&mut self, now: u64) { self.fifo_drain(now); }
}
