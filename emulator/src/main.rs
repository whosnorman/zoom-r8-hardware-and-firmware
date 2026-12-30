//! r8emu: runs this repository's R8 apps headless and serves the browser viewer.
//!   r8emu serve [--card card.img] [--port 8088] [--web DIR] [--app FILE.BIN]
//!   r8emu trace FILE.BIN [--card IMG] [--scale K] [--every CYCLES] [--count N]    state digests, for test/lockstep.py
//!   r8emu bench FILE.BIN [--card IMG] [--seconds S] [--warp CYCLES]    speed on this computer
mod board; mod cpu; mod decode; mod machine; mod sd; mod server; mod usb;
use machine::Machine;

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let opt = |n: &str| args.iter().position(|a| a == n).and_then(|i| args.get(i + 1)).cloned();
    let num = |n: &str, d: u64| opt(n).map_or(d, |v| v.parse().expect(n));
    let here = env!("CARGO_MANIFEST_DIR");
    match args.first().map(String::as_str) {
        Some("serve") => {
            let card = opt("--card").unwrap_or(format!("{here}/card.img"));
            if !std::path::Path::new(&card).exists() { eprintln!("no card image at {card}: make one with mkcard.py"); std::process::exit(1); }
            server::serve(card, opt("--app"), opt("--web").unwrap_or(format!("{here}/web")), num("--port", 8088) as u16)
        }
        Some("trace") => {
            let mut m = Machine::new(opt("--card"), Some(args[1].clone()), num("--scale", 1));
            m.cpu.board.ext.remove(&0x88);                       // the reference models GP6 as all low
            m.cpu.board.usb.cable = false;                       // and no computer on the USB cable
            let every = num("--every", 1000);
            for k in 1..=num("--count", 1000) {
                m.cpu.run(k * every);
                if let Some(f) = &m.cpu.fault { println!("fault {f}"); break; }
                println!("{} {:x} {:08x}", m.cpu.cycle, m.cpu.pc, m.cpu.digest());
            }
        }
        Some("bench") => {
            let mut m = Machine::new(opt("--card"), Some(args[1].clone()), 1);
            m.cpu.warp = num("--warp", 0); m.cpu.board.faders = [64; 9];
            for s in 0..num("--seconds", 5) {
                let (t, p) = (std::time::Instant::now(), m.cpu.packets); let to = m.cpu.cycle + 360_000_000;
                while m.cpu.cycle < to && m.advance(to) {}
                let dt = t.elapsed().as_secs_f64();
                println!("second {s}: {:.2}x real time, {:.0} M packets/s, underruns {}", 1.0 / dt, (m.cpu.packets - p) as f64 / dt / 1e6, m.cpu.board.underruns);
                if let Some(f) = &m.cpu.fault { println!("fault {f}"); return; }
            }
            for y in 0..64 { println!("{}", (0..128).map(|x| if m.cpu.board.lcd[y / 8 * 128 + x] >> (y % 8) & 1 == 1 { '#' } else { '.' }).collect::<String>()); }
        }
        _ => { eprintln!("usage: r8emu serve|trace|bench (see src/main.rs)"); std::process::exit(2); }
    }
}
