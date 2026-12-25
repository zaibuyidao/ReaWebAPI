//! A small dependency-free WASM client. The browser owns the socket and token.
#![no_std]

use core::fmt::{self, Write};

#[link(wasm_import_module = "browser")]
extern "C" {
    fn send(ptr: *const u8, len: usize);
}

struct Message {
    bytes: [u8; 512],
    len: usize,
}

impl Write for Message {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        let end = self.len + s.len();
        self.bytes.get_mut(self.len..end).ok_or(fmt::Error)?.copy_from_slice(s.as_bytes());
        self.len = end;
        Ok(())
    }
}

#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    core::arch::wasm32::unreachable()
}

// Build the actual SDK requests here. IDs 1 and 2 are reserved for the browser handshake.
#[no_mangle]
pub extern "C" fn request(id: u32, action: u32) -> bool {
    if id < 3 { return false; }
    let (method, params) = match action {
        0 => ("native.batch", r#"{"calls":[{"name":"CountTracks","args":[0]},{"name":"GetPlayState"},{"name":"GetPlayPosition"},{"name":"GetCursorPosition"}]}"#),
        1 => ("native.call", r#"{"name":"OnPlayButton"}"#),
        2 => ("native.call", r#"{"name":"OnPauseButton"}"#),
        3 => ("native.call", r#"{"name":"OnStopButton"}"#),
        _ => return false,
    };
    let mut msg = Message { bytes: [0; 512], len: 0 };
    if write!(msg, r#"{{"type":"request","id":{id},"method":"{method}","params":{params}}}"#).is_err() {
        return false;
    }
    // The import copies the UTF-8 bytes synchronously before this stack frame returns.
    unsafe { send(msg.bytes.as_ptr(), msg.len) };
    true
}
