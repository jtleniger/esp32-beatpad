//! Serial-to-MIDI bridge for the esp32-beatpad firmware.
//!
//! Opens the mixer serial port, parses the framed protocol, and forwards the
//! MIDI messages to a virtual or named MIDI output. On Linux and macOS the
//! default is a virtual ALSA/CoreMIDI port named "Beatpad". On Windows, use
//! `--midi` to select a loopMIDI or hardware port.

mod protocol;

use std::io::{ErrorKind, Write};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::Duration;

use anyhow::{anyhow, bail, Context, Result};
use midir::{MidiOutput, MidiOutputConnection, MidiOutputPort};
use protocol::{Frame, Parser};

const DEFAULT_BAUD: u32 = 460_800;

const HELP: &str = "\
beatpad-midi - serial-to-MIDI bridge for the esp32-beatpad

USAGE:
    beatpad-midi --port <SERIAL> [OPTIONS]

OPTIONS:
    --port <SERIAL>   Serial device (Linux: /dev/ttyUSB0, Windows: COM3).
                      If omitted and exactly one serial port exists, use it.
    --baud <RATE>     Serial baud rate (default: 460800).
    --midi <NAME>     Connect to an existing MIDI output whose name matches.
                      Use --list to see the names.
    --dump            Print MIDI messages as hex instead of opening a MIDI port.
                      Useful for testing without a MIDI device.
    --list            List serial ports and MIDI outputs, then exit.
    --verbose, -v     Print each forwarded MIDI message and parser errors.
    --help, -h        Print this help.
    --version         Print the program version.

Without --midi, Linux and macOS create a virtual MIDI port named \"Beatpad\".
Connect your DAW or MIDI monitor to that port. Windows has no native virtual
MIDI ports: start a loopback driver such as loopMIDI, then pass --midi with its
port name (or omit --midi when it is the only MIDI output).

Press Ctrl-C to stop. The bridge sends All Notes Off on every MIDI channel.
";

struct Options {
    port: Option<String>,
    baud: u32,
    midi_out: Option<String>,
    list: bool,
    dump: bool,
    verbose: bool,
}

enum Sink {
    Midi(MidiOutputConnection),
    Dump,
}

impl Sink {
    fn send(&mut self, message: &[u8]) -> Result<()> {
        match self {
            Sink::Midi(connection) => connection
                .send(message)
                .map_err(|error| anyhow!("MIDI send failed: {error}")),
            Sink::Dump => {
                let mut stdout = std::io::stdout().lock();
                write!(stdout, "midi")?;
                for byte in message {
                    write!(stdout, " {byte:02X}")?;
                }
                writeln!(stdout)?;
                stdout.flush()?;
                Ok(())
            }
        }
    }

    fn all_notes_off(&mut self) {
        for channel in 0..16u8 {
            // Control change 123 (All Notes Off), value 0.
            let _ = self.send(&[0xB0 | channel, 123, 0]);
        }
    }
}

fn main() {
    if let Err(error) = run() {
        eprintln!("error: {error:#}");
        std::process::exit(1);
    }
}

fn run() -> Result<()> {
    let options = parse_args()?;

    if options.list {
        print_serial_ports();
        print_midi_outputs();
        return Ok(());
    }

    let port_name = match options.port.clone() {
        Some(port) => port,
        None => pick_serial_port()?,
    };

    let mut sink = open_sink(&options)?;

    let mut port = serialport::new(&port_name, options.baud)
        .timeout(Duration::from_millis(200))
        .open()
        .with_context(|| format!("cannot open serial port {port_name}"))?;

    eprintln!("serial: {port_name} at {} baud", options.baud);

    let running = Arc::new(AtomicBool::new(true));
    {
        let running = Arc::clone(&running);
        ctrlc::set_handler(move || running.store(false, Ordering::SeqCst))
            .context("cannot install Ctrl-C handler")?;
    }

    let mut parser = Parser::new();
    let mut buffer = [0u8; 1024];
    let mut midi_count: u64 = 0;
    let mut log_count: u64 = 0;

    while running.load(Ordering::SeqCst) {
        match port.read(&mut buffer) {
            Ok(0) => {}
            Ok(count) => {
                let mut send_error: Option<anyhow::Error> = None;
                parser.feed(&buffer[..count], |result| match result {
                    Ok(Frame::Midi(message)) => {
                        midi_count += 1;
                        if options.verbose {
                            eprintln!("{}", describe_midi(&message));
                        }
                        if send_error.is_none() {
                            if let Err(error) = sink.send(&message) {
                                send_error = Some(error);
                            }
                        }
                    }
                    Ok(Frame::Log(text)) => {
                        log_count += 1;
                        eprintln!("# {text}");
                    }
                    Err(error) => {
                        if options.verbose {
                            eprintln!("protocol: {error}");
                        }
                    }
                });
                if let Some(error) = send_error {
                    return Err(error);
                }
            }
            Err(error) if error.kind() == ErrorKind::TimedOut => {}
            Err(error) if error.kind() == ErrorKind::Interrupted => {}
            Err(error) => {
                return Err(error)
                    .with_context(|| format!("cannot read from serial port {port_name}"));
            }
        }
    }

    sink.all_notes_off();
    eprintln!(
        "stopped: {midi_count} MIDI messages, {log_count} log frames, \
         {} checksum errors, {} framing errors, {} discarded bytes",
        parser.checksum_errors, parser.framing_errors, parser.discarded_bytes
    );
    Ok(())
}

fn parse_args() -> Result<Options> {
    let mut options = Options {
        port: None,
        baud: DEFAULT_BAUD,
        midi_out: None,
        list: false,
        dump: false,
        verbose: false,
    };

    let mut args = std::env::args().skip(1);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--port" => {
                options.port = Some(
                    args.next()
                        .ok_or_else(|| anyhow!("--port needs a serial device path"))?,
                );
            }
            "--baud" => {
                let value = args.next().ok_or_else(|| anyhow!("--baud needs a rate"))?;
                options.baud = value
                    .parse()
                    .with_context(|| format!("invalid baud rate {value}"))?;
            }
            "--midi" => {
                options.midi_out = Some(
                    args.next()
                        .ok_or_else(|| anyhow!("--midi needs an output port name"))?,
                );
            }
            "--dump" => options.dump = true,
            "--list" => options.list = true,
            "--verbose" | "-v" => options.verbose = true,
            "--help" | "-h" => {
                print!("{HELP}");
                std::process::exit(0);
            }
            "--version" => {
                println!("beatpad-midi {}", env!("CARGO_PKG_VERSION"));
                std::process::exit(0);
            }
            other => bail!("unknown argument {other}; use --help"),
        }
    }

    if options.dump && options.midi_out.is_some() {
        bail!("--dump and --midi cannot be used together");
    }

    Ok(options)
}

fn pick_serial_port() -> Result<String> {
    let ports = serialport::available_ports().context("cannot enumerate serial ports")?;
    if ports.len() == 1 {
        return Ok(ports[0].port_name.clone());
    }
    if ports.is_empty() {
        bail!("no serial ports found; pass --port or connect the board");
    }
    let names: Vec<&str> = ports.iter().map(|port| port.port_name.as_str()).collect();
    bail!(
        "multiple serial ports found ({}); pass --port",
        names.join(", ")
    );
}

fn print_serial_ports() {
    println!("Serial ports:");
    match serialport::available_ports() {
        Ok(ports) if ports.is_empty() => println!("  (none)"),
        Ok(ports) => {
            for port in ports {
                println!("  {} ({:?})", port.port_name, port.port_type);
            }
        }
        Err(error) => println!("  (cannot enumerate: {error})"),
    }
}

fn print_midi_outputs() {
    println!("MIDI outputs:");
    match MidiOutput::new("beatpad-midi-list") {
        Ok(output) => {
            let ports = output.ports();
            if ports.is_empty() {
                println!("  (none)");
            }
            for port in ports {
                match output.port_name(&port) {
                    Ok(name) => println!("  {name}"),
                    Err(error) => println!("  (unnamed port: {error})"),
                }
            }
        }
        Err(error) => println!("  (MIDI unavailable: {error})"),
    }
}

fn open_sink(options: &Options) -> Result<Sink> {
    if options.dump {
        eprintln!("MIDI output: dump mode (hex on stdout)");
        return Ok(Sink::Dump);
    }

    let output = MidiOutput::new("beatpad-midi").context("cannot initialize MIDI output")?;

    if let Some(name) = &options.midi_out {
        let port = select_output_port(&output, name)?;
        let port_name = output.port_name(&port).unwrap_or_else(|_| name.to_owned());
        let connection = output
            .connect(&port, "beatpad-midi")
            .map_err(|error| anyhow!("cannot connect to MIDI output {port_name}: {error}"))?;
        eprintln!("MIDI output: {port_name}");
        return Ok(Sink::Midi(connection));
    }

    #[cfg(unix)]
    {
        use midir::ext::VirtualOutput;

        let connection = output
            .create_virtual("Beatpad")
            .map_err(|error| anyhow!("cannot create virtual MIDI port: {error}"))?;
        eprintln!("MIDI output: virtual port \"Beatpad\"");
        Ok(Sink::Midi(connection))
    }

    #[cfg(not(unix))]
    {
        let ports = output.ports();
        if ports.len() != 1 {
            bail!(
                "Windows needs --midi <NAME> (or exactly one MIDI output). \
                 Run --list to see the names. A virtual port driver such as \
                 loopMIDI works well."
            );
        }
        let port = ports.into_iter().next().unwrap();
        let port_name = output.port_name(&port)?;
        let connection = output
            .connect(&port, "beatpad-midi")
            .map_err(|error| anyhow!("cannot connect to MIDI output {port_name}: {error}"))?;
        eprintln!("MIDI output: {port_name}");
        Ok(Sink::Midi(connection))
    }
}

fn select_output_port(output: &MidiOutput, query: &str) -> Result<MidiOutputPort> {
    let query_lower = query.to_lowercase();
    let mut exact: Option<MidiOutputPort> = None;
    let mut partial: Vec<(MidiOutputPort, String)> = Vec::new();

    for port in output.ports() {
        let name = output.port_name(&port).unwrap_or_default();
        if name.eq_ignore_ascii_case(query) {
            exact = Some(port);
        } else if name.to_lowercase().contains(&query_lower) {
            partial.push((port, name));
        }
    }

    if let Some(port) = exact {
        return Ok(port);
    }
    match partial.len() {
        1 => Ok(partial.remove(0).0),
        0 => bail!("no MIDI output matches {query}; run --list to see the names"),
        _ => {
            let names: Vec<String> = partial.into_iter().map(|(_, name)| name).collect();
            bail!(
                "MIDI output name {query} is ambiguous: {}",
                names.join(", ")
            );
        }
    }
}

fn describe_midi(message: &[u8]) -> String {
    let status = message[0];
    let channel = (status & 0x0F) + 1;
    match status & 0xF0 {
        0x90 if message.get(2).copied().unwrap_or(0) != 0 => format!(
            "note_on  ch={channel} note={} velocity={}",
            message[1], message[2]
        ),
        0x90 => format!("note_off ch={channel} note={}", message[1]),
        0x80 => format!("note_off ch={channel} note={}", message[1]),
        0xB0 => format!(
            "control  ch={channel} controller={} value={}",
            message[1], message[2]
        ),
        _ => format!("midi {:02X?}", message),
    }
}
