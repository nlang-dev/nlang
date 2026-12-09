// --==:: N Language. ::==--
// Module: N -> Tests -> Safety -> global_stack_escape -> Rust

use std::cell::RefCell;
thread_local! { static SAVED: RefCell<Option<&'static i32>> = const { RefCell::new(None) }; }
fn remember() {
    let value = 7;
    SAVED.with(|slot| *slot.borrow_mut() = Some(&value));
}
fn main() { remember(); }
