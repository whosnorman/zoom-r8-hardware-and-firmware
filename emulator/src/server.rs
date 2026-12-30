//! The emulator thread, paced to real time, and the web server: static files, and the viewer protocol on /ws.
//! To the viewer: [1, contrast, 1024 LCD bytes] [2, power, 8 LED bytes, pads, GPIO LEDs, 9 faders] [3, 0, rate u16, i16 stereo...]
//! [4, serial output...] and JSON status. From it: JSON controls, and [5, 0, i16 stereo at 44.1 kHz...] as the inputs.
use crate::machine::Machine;
use std::{io::{Read, Write}, net::{TcpListener, TcpStream}, sync::{mpsc::*, Arc, Mutex}, thread, time::{Duration, Instant}};
use tungstenite::Message;

enum Cmd { Key(u8, bool), Fader(u8, u8), Wheel(i32), Pad(u8, u8), Tempo(bool), Power(bool), Serial(String), Line(Vec<[i16; 2]>), Hello(SyncSender<Message>) }
const HZ: u64 = 360_000_000;
const SLICE: u64 = HZ / 5000;                                               // shorter than the McASP FIFO lasts

pub fn serve(card: String, app: Option<String>, web: String, port: u16) {
    let (tx, rx) = channel();
    let mut m = Machine::new(Some(card), app, 1); m.cpu.board.faders = [64, 64, 64, 64, 64, 64, 64, 64, 100];
    thread::spawn(move || emulate(m, rx));
    let l = TcpListener::bind(("127.0.0.1", port)).unwrap_or_else(|e| panic!("port {port}: {e}"));
    println!("R8 emulator: http://localhost:{port}");
    let web = Arc::new(web); let tx = Arc::new(Mutex::new(tx));
    for s in l.incoming().flatten() { let (w, t) = (web.clone(), tx.lock().unwrap().clone()); thread::spawn(move || { client(s, &w, t); }); }
}

fn emulate(mut m: Machine, rx: Receiver<Cmd>) {
    #[cfg(target_os = "macos")] {                                           // sound must keep up when the computer is busy
        extern "C" { fn pthread_set_qos_class_self_np(class: u32, relative: i32) -> i32; }
        unsafe { pthread_set_qos_class_self_np(0x21, 0); }                  // user-interactive
    }
    let mut peers: Vec<SyncSender<Message>> = vec![];
    let (mut lcd_gen, mut panel_gen) = (0, 0);
    let mut base = (Instant::now(), 0f64);                                  // wall time, and emulated seconds since
    let mut stat = (Instant::now(), 0f64); let mut frame = Instant::now(); let mut audio = Instant::now(); let mut speed = 1.0;
    loop {
        let mut hello = false;
        while let Ok(c) = rx.try_recv() {
            let now = m.cpu.cycle; let b = &mut m.cpu.board;
            match c {
                Cmd::Key(id, d) if m.on => b.panel_send(&[id, if d { 3 } else { 4 }], now),
                Cmd::Fader(n, v) => { if b.faders[n as usize] != v { b.faders[n as usize] = v; b.panel_gen += 1; if m.on { b.panel_send(&[0xC3 + n, v], now); } } }
                Cmd::Wheel(d) if m.on => for _ in 0..d.unsigned_abs().min(64) { b.panel_send(&[0xD0, if d > 0 { 1 } else { 0x7F }], now); },
                Cmd::Pad(n, v) if m.on => { let bit = 1u32 << (n - 1); b.panel_send(&[0xF0, (bit >> 4) as u8, (bit & 15) as u8, v], now); }
                Cmd::Tempo(d) => { b.ext.insert(0x88, if d { 2 } else { 3 }); }
                Cmd::Power(true) if !m.on || b.ext[&0xB0] == 0 => m.power_on(),
                Cmd::Power(false) => { b.ext.insert(0xB0, 0); if m.cpu.fault.is_some() { m.on = false; m.cpu.board.panel_gen += 1; } }
                Cmd::Serial(s) => b.usb.console_in.extend(s.bytes()),
                Cmd::Line(d) => { b.line_in.extend(d); let n = b.line_in.len(); if n > 8820 { b.line_in.drain(..n - 4410); } }
                Cmd::Hello(p) => { peers.push(p); hello = true; }
                _ => {}
            }
        }
        // ---- run up to the wall clock, 0.2 ms at a time
        let want = base.0.elapsed().as_secs_f64();
        if want - base.1 > 0.1 { base = (Instant::now(), 0.0); }              // too slow for real time: let the clock slip
        else if want > base.1 {
            let behind = want - base.1; let (c0, s0) = (m.cpu.cycle, m.cpu.stalls);
            m.cpu.warp = if behind > 0.003 { 4000 } else { 0 };
            if behind > 0.006 { m.cpu.stall(((behind * HZ as f64) as u64).min(SLICE * 3 / 4)); }
            if m.advance(c0 + SLICE) && m.cpu.cycle > c0 { let d = (m.cpu.cycle - c0) as f64 / HZ as f64; base.1 += d; stat.1 += d - (m.cpu.stalls - s0) as f64 / HZ as f64; }
            else { base.1 += 0.001; stat.1 += 0.001; }                          // off, faulted or just reset
        } else { thread::sleep(Duration::from_micros(300)); }
        // ---- tell the viewers
        let b = &mut m.cpu.board; let mut out: Vec<Message> = vec![];
        if !b.usb.console_out.is_empty() { let mut v = vec![4]; v.append(&mut b.usb.console_out); out.push(Message::Binary(v)); }
        if audio.elapsed() > Duration::from_millis(10) {
            audio = Instant::now();
            if !b.out.is_empty() { let mut v = vec![3, 0]; v.extend((b.fs as u16).to_le_bytes()); for s in b.out.drain(..) { v.extend(s.to_le_bytes()); } out.push(Message::Binary(v)); }
        }
        if hello || frame.elapsed() > Duration::from_millis(16) {
            frame = Instant::now();
            if hello || b.lcd_gen != lcd_gen { lcd_gen = b.lcd_gen; let mut v = vec![1, b.contrast]; v.extend(b.lcd); out.push(Message::Binary(v)); }
            if hello || b.panel_gen != panel_gen {
                panel_gen = b.panel_gen; let mut v = vec![2, m.on as u8]; v.extend(b.leds); v.extend([b.pads, if m.on { b.gpio_leds() } else { 0 }]); v.extend(b.faders); out.push(Message::Binary(v));
            }
        }
        let e = stat.0.elapsed().as_secs_f64();
        if hello || e > 0.5 {
            if e > 0.2 { speed = stat.1 / e; stat = (Instant::now(), 0.0); }
            let fault = m.cpu.fault.as_ref().map_or("null".into(), |f| format!("{f:?}"));
            out.push(Message::Text(format!("{{\"speed\":{speed:.3},\"fault\":{fault},\"usb\":\"{}\",\"underruns\":{}}}", b.usb.state(), b.underruns)));
        }
        for msg in out { peers.retain(|p| !matches!(p.try_send(msg.clone()), Err(TrySendError::Disconnected(_)))); }
    }
}

/// a field of the viewer's flat JSON messages
fn field<'a>(s: &'a str, k: &str) -> Option<&'a str> { let p = format!("\"{k}\":"); let i = s.find(&p)? + p.len(); Some(s[i..].trim_start()) }
fn int(s: &str, k: &str) -> Option<i32> { let v = field(s, k)?; v[..v.find([',', '}'])?].trim().parse::<f64>().ok().map(|x| x as i32) }
fn text(s: &str, k: &str) -> Option<String> {
    let mut it = field(s, k)?.strip_prefix('"')?.chars(); let mut o = String::new();
    loop { match it.next()? { '"' => return Some(o), '\\' => match it.next()? { 'n' => o.push('\n'), 'r' => o.push('\r'), 't' => o.push('\t'), 'b' => o.push('\x08'),
        'u' => { let h: String = it.by_ref().take(4).collect(); o.push(char::from_u32(u32::from_str_radix(&h, 16).ok()?)?) } c => o.push(c) }, c => o.push(c) } }
}
fn parse(s: &str) -> Option<Cmd> {
    let flag = |k| field(s, k).map(|v| v.starts_with("true"));
    Some(match text(s, "t")?.as_str() {
        "key" => Cmd::Key(u8::try_from(int(s, "id")?).ok().filter(|i| (0x80..=0xA7).contains(i))?, flag("down")?),
        "fader" => Cmd::Fader(int(s, "n")?.clamp(0, 8) as u8, int(s, "v")?.clamp(0, 127) as u8),
        "wheel" => Cmd::Wheel(int(s, "d")?), "pad" => Cmd::Pad(int(s, "n")?.clamp(1, 8) as u8, int(s, "v")?.clamp(0, 127) as u8),
        "tempo" => Cmd::Tempo(flag("down")?), "power" => Cmd::Power(flag("on")?), "serial" => Cmd::Serial(text(s, "s")?),
        _ => return None,
    })
}

fn client(mut s: TcpStream, web: &str, tx: Sender<Cmd>) -> Option<()> {
    let mut head = [0; 4096]; let n = s.peek(&mut head).ok()?; let req = String::from_utf8_lossy(&head[..n]).into_owned();
    let path = req.split_whitespace().nth(1)?.split('?').next()?.to_string();
    if path != "/ws" {
        let _ = s.read(&mut head);
        let p = if path == "/" { "/index.html" } else { &path };
        let ty = match p.rsplit('.').next()? { "html" => "text/html; charset=utf-8", "js" | "mjs" => "text/javascript", "css" => "text/css", "png" => "image/png", "jpg" => "image/jpeg", "svg" => "image/svg+xml", "woff2" => "font/woff2", "json" => "application/json", _ => "application/octet-stream" };
        let file = if p.contains("..") { None } else { std::fs::read(format!("{web}{p}")).ok() };
        let (code, body) = match file { Some(b) => ("200 OK", b), None => ("404 Not Found", b"not found".to_vec()) };
        let _ = s.write_all(format!("HTTP/1.1 {code}\r\nContent-Type: {ty}\r\nContent-Length: {}\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n", body.len()).as_bytes());
        let _ = s.write_all(&body); return None;
    }
    // only pages served by this server may drive the emulator
    let line = |k: &str| req.lines().find(|l| l.to_ascii_lowercase().starts_with(k)).map(|l| l[k.len()..].trim().to_string());
    if let (Some(o), Some(h)) = (line("origin:"), line("host:")) { if o != format!("http://{h}") { return None; } }
    s.set_nodelay(true).ok()?;
    let mut ws = tungstenite::accept(s).ok()?; ws.get_ref().set_read_timeout(Some(Duration::from_millis(4))).ok()?;
    let (ptx, prx) = sync_channel(2000); tx.send(Cmd::Hello(ptx)).ok()?;
    loop {
        match ws.read() {
            Ok(Message::Text(t)) => if let Some(c) = parse(&t) { tx.send(c).ok()?; },
            Ok(Message::Binary(d)) if d.first() == Some(&5) => { tx.send(Cmd::Line(d[2..].chunks_exact(4).map(|c| [i16::from_le_bytes([c[0], c[1]]), i16::from_le_bytes([c[2], c[3]])]).collect())).ok()?; }
            Ok(Message::Close(_)) => return None,
            Ok(_) => {}
            Err(tungstenite::Error::Io(e)) if matches!(e.kind(), std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut) => {}
            Err(_) => return None,
        }
        for m in prx.try_iter() { ws.write(m).ok()?; }
        ws.flush().ok()?;
    }
}
