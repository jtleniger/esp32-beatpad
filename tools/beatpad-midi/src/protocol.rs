//! Parser for the beatpad serial protocol v1.
//!
//! The firmware sends binary frames; see `docs/serial-protocol.md` and
//! `lib/protocol/protocol.h`. The parser accepts arbitrary chunks, skips
//! bytes until a sync pair, rejects bad checksums, and resynchronizes after
//! corruption without losing the rest of the stream.

use std::fmt;

pub const SYNC0: u8 = 0xA5;
pub const SYNC1: u8 = 0x5A;
pub const VERSION: u8 = 1;
pub const TYPE_MIDI: u8 = 0x01;
pub const TYPE_LOG: u8 = 0x02;
pub const HEADER_SIZE: usize = 5;
pub const MAX_PAYLOAD: usize = 64;
pub const MAX_FRAME_SIZE: usize = HEADER_SIZE + MAX_PAYLOAD + 1;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Frame {
    /// One complete MIDI channel-voice message, status byte first.
    Midi(Vec<u8>),
    /// Diagnostic text with no line terminator.
    Log(String),
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ParseError {
    BadVersion(u8),
    BadType(u8),
    PayloadTooLong(usize),
    Checksum { expected: u8, actual: u8 },
    InvalidMidi(Vec<u8>),
}

impl fmt::Display for ParseError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            ParseError::BadVersion(version) => {
                write!(f, "unsupported protocol version {version}")
            }
            ParseError::BadType(kind) => write!(f, "unknown frame type 0x{kind:02X}"),
            ParseError::PayloadTooLong(length) => {
                write!(f, "payload length {length} exceeds {MAX_PAYLOAD}")
            }
            ParseError::Checksum { expected, actual } => write!(
                f,
                "checksum mismatch: frame says 0x{expected:02X}, computed 0x{actual:02X}"
            ),
            ParseError::InvalidMidi(bytes) => {
                write!(f, "invalid MIDI message {bytes:02X?}")
            }
        }
    }
}

impl std::error::Error for ParseError {}

/// CRC-8/ATM, polynomial 0x07, initial value 0, no reflection, no final XOR.
pub fn crc8(data: &[u8]) -> u8 {
    let mut crc = 0u8;
    for &byte in data {
        crc ^= byte;
        for _ in 0..8 {
            crc = if crc & 0x80 != 0 {
                (crc << 1) ^ 0x07
            } else {
                crc << 1
            };
        }
    }
    crc
}

#[derive(Debug, Default)]
pub struct Parser {
    buffer: Vec<u8>,
    pub discarded_bytes: u64,
    pub checksum_errors: u64,
    pub framing_errors: u64,
}

impl Parser {
    pub fn new() -> Self {
        Self {
            buffer: Vec::with_capacity(MAX_FRAME_SIZE),
            ..Self::default()
        }
    }

    /// Feeds one serial chunk. Produces every complete frame or error that the
    /// chunk completes, in stream order.
    pub fn feed<F>(&mut self, bytes: &[u8], mut on_result: F)
    where
        F: FnMut(Result<Frame, ParseError>),
    {
        for &byte in bytes {
            self.buffer.push(byte);
            self.drain(&mut on_result);
        }
    }

    fn drain<F>(&mut self, on_result: &mut F)
    where
        F: FnMut(Result<Frame, ParseError>),
    {
        loop {
            if self.buffer.len() < 2 {
                if self.buffer.len() == 1 && self.buffer[0] != SYNC0 {
                    self.buffer.clear();
                    self.discarded_bytes += 1;
                }
                return;
            }

            if self.buffer[0] != SYNC0 || self.buffer[1] != SYNC1 {
                self.buffer.remove(0);
                self.discarded_bytes += 1;
                continue;
            }

            if self.buffer.len() < HEADER_SIZE {
                return;
            }

            let version = self.buffer[2];
            if version != VERSION {
                self.framing_errors += 1;
                on_result(Err(ParseError::BadVersion(version)));
                self.buffer.remove(0);
                continue;
            }

            let payload_len = self.buffer[4] as usize;
            if payload_len > MAX_PAYLOAD {
                self.framing_errors += 1;
                on_result(Err(ParseError::PayloadTooLong(payload_len)));
                self.buffer.remove(0);
                continue;
            }

            let total = HEADER_SIZE + payload_len + 1;
            if self.buffer.len() < total {
                return;
            }

            let expected = self.buffer[total - 1];
            let actual = crc8(&self.buffer[2..HEADER_SIZE + payload_len]);
            if expected != actual {
                self.checksum_errors += 1;
                on_result(Err(ParseError::Checksum { expected, actual }));
                self.buffer.remove(0);
                continue;
            }

            let kind = self.buffer[3];
            let payload = self.buffer[HEADER_SIZE..HEADER_SIZE + payload_len].to_vec();
            self.buffer.drain(..total);

            let result = match kind {
                TYPE_MIDI => validate_midi(&payload).map(|_| Frame::Midi(payload)),
                TYPE_LOG => Ok(Frame::Log(String::from_utf8_lossy(&payload).into_owned())),
                _ => Err(ParseError::BadType(kind)),
            };

            if result.is_err() {
                self.framing_errors += 1;
            }
            on_result(result);
        }
    }
}

fn validate_midi(payload: &[u8]) -> Result<(), ParseError> {
    let Some((&status, data)) = payload.split_first() else {
        return Err(ParseError::InvalidMidi(payload.to_vec()));
    };
    if !(0x80..0xF0).contains(&status) {
        return Err(ParseError::InvalidMidi(payload.to_vec()));
    }
    let expected_len = match status & 0xF0 {
        0x80 | 0x90 | 0xA0 | 0xB0 | 0xE0 => 3,
        0xC0 | 0xD0 => 2,
        _ => return Err(ParseError::InvalidMidi(payload.to_vec())),
    };
    if payload.len() != expected_len || data.iter().any(|&byte| byte >= 0x80) {
        return Err(ParseError::InvalidMidi(payload.to_vec()));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn feed_all(parser: &mut Parser, chunks: &[&[u8]]) -> Vec<Result<Frame, ParseError>> {
        let mut results = Vec::new();
        for chunk in chunks {
            parser.feed(chunk, |result| results.push(result));
        }
        results
    }

    fn note_on_frame() -> Vec<u8> {
        vec![0xA5, 0x5A, 0x01, 0x01, 0x03, 0x99, 0x24, 0x60, 0x3F]
    }

    #[test]
    fn crc_known_vector() {
        assert_eq!(0xF4, crc8(b"123456789"));
    }

    #[test]
    fn parses_note_on() {
        let mut parser = Parser::new();
        let results = feed_all(&mut parser, &[&note_on_frame()]);
        assert_eq!(results, vec![Ok(Frame::Midi(vec![0x99, 0x24, 0x60]))]);
    }

    #[test]
    fn parses_one_byte_at_a_time() {
        let frame = note_on_frame();
        let chunks: Vec<&[u8]> = frame.chunks(1).collect();
        let mut parser = Parser::new();
        let results = feed_all(&mut parser, &chunks);
        assert_eq!(results, vec![Ok(Frame::Midi(vec![0x99, 0x24, 0x60]))]);
    }

    #[test]
    fn ignores_leading_garbage_and_between_frames() {
        let frame = note_on_frame();
        let mut input = vec![0x00, 0x7F, 0xA5, 0x11];
        input.extend_from_slice(&frame);
        input.extend_from_slice(&[0x00, 0x42]);
        input.extend_from_slice(&frame);

        let mut parser = Parser::new();
        let results = feed_all(&mut parser, &[&input]);
        assert_eq!(
            results,
            vec![
                Ok(Frame::Midi(vec![0x99, 0x24, 0x60])),
                Ok(Frame::Midi(vec![0x99, 0x24, 0x60])),
            ]
        );
        assert_eq!(6, parser.discarded_bytes);
    }

    #[test]
    fn rejects_bad_checksum_and_recovers() {
        let mut bad = note_on_frame();
        bad[8] ^= 0x01;
        let mut input = bad;
        input.extend_from_slice(&note_on_frame());

        let mut parser = Parser::new();
        let results = feed_all(&mut parser, &[&input]);
        assert!(matches!(results[0], Err(ParseError::Checksum { .. })));
        assert_eq!(Ok(Frame::Midi(vec![0x99, 0x24, 0x60])), results[1]);
        assert_eq!(1, parser.checksum_errors);
    }

    #[test]
    fn resynchronizes_when_payload_contains_sync_bytes() {
        let mut payload = vec![b'#'];
        payload.extend_from_slice(&[0xA5, 0x5A]);
        let frame = log_frame(&payload);
        let mut input = vec![0x00];
        input.extend_from_slice(&frame);

        let mut parser = Parser::new();
        let results = feed_all(&mut parser, &[&input]);
        assert_eq!(1, results.len());
        match &results[0] {
            Ok(Frame::Log(text)) => assert_eq!("#\u{fffd}Z", text),
            other => panic!("unexpected result: {other:?}"),
        }
    }

    #[test]
    fn rejects_bad_version_and_recovers() {
        let mut bad = note_on_frame();
        bad[2] = 2;
        let mut input = bad;
        input.extend_from_slice(&note_on_frame());

        let mut parser = Parser::new();
        let results = feed_all(&mut parser, &[&input]);
        assert_eq!(Some(&Err(ParseError::BadVersion(2))), results.first());
        assert_eq!(Ok(Frame::Midi(vec![0x99, 0x24, 0x60])), results[1]);
    }

    #[test]
    fn rejects_oversized_payload_length() {
        let frame = [0xA5, 0x5A, 0x01, 0x01, 65];
        let mut parser = Parser::new();
        let results = feed_all(&mut parser, &[&frame]);
        assert_eq!(
            results,
            vec![Err(ParseError::PayloadTooLong(MAX_PAYLOAD + 1))]
        );
    }

    #[test]
    fn rejects_unknown_type() {
        let mut frame = log_frame(b"hello");
        frame[3] = 0x7E;
        let last = frame.len() - 1;
        frame[last] = crc8(&frame[2..last]);
        let mut parser = Parser::new();
        let results = feed_all(&mut parser, &[&frame]);
        assert_eq!(results, vec![Err(ParseError::BadType(0x7E))]);
    }

    #[test]
    fn rejects_midi_status_with_wrong_length() {
        let payload = vec![0x99, 0x24];
        let frame = midi_frame(&payload);
        let mut parser = Parser::new();
        let results = feed_all(&mut parser, &[&frame]);
        assert_eq!(results, vec![Err(ParseError::InvalidMidi(payload))]);
    }

    #[test]
    fn parses_log_frame() {
        let frame = log_frame(b"pad=0,note=36");
        let mut parser = Parser::new();
        let results = feed_all(&mut parser, &[&frame]);
        assert_eq!(results, vec![Ok(Frame::Log("pad=0,note=36".to_owned()))]);
    }

    #[test]
    fn parses_multiple_frames_in_one_chunk() {
        let mut input = note_on_frame();
        input.extend_from_slice(&log_frame(b"hello"));
        input.extend_from_slice(&note_on_frame());
        let mut parser = Parser::new();
        let results = feed_all(&mut parser, &[&input]);
        assert_eq!(3, results.len());
        assert_eq!(Ok(Frame::Log("hello".to_owned())), results[1]);
    }

    fn midi_frame(payload: &[u8]) -> Vec<u8> {
        make_frame(TYPE_MIDI, payload)
    }

    fn log_frame(payload: &[u8]) -> Vec<u8> {
        make_frame(TYPE_LOG, payload)
    }

    fn make_frame(kind: u8, payload: &[u8]) -> Vec<u8> {
        let mut frame = vec![SYNC0, SYNC1, VERSION, kind, payload.len() as u8];
        frame.extend_from_slice(payload);
        frame.push(crc8(&frame[2..]));
        frame
    }
}
