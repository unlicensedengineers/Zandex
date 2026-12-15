// A proc-macro of our own: rustc loads this crate as a shared library.
use proc_macro::TokenStream;

/// `#[derive(Hello)]` adds `fn hello() -> String` naming the type.
#[proc_macro_derive(Hello)]
pub fn derive_hello(input: TokenStream) -> TokenStream {
    let mut name = String::new();
    let mut next = false;
    for tt in input {
        let s = tt.to_string();
        if next {
            name = s;
            break;
        }
        if s == "struct" || s == "enum" {
            next = true;
        }
    }
    format!("impl {name} {{ pub fn hello() -> String {{ \"hello from {name}\".to_string() }} }}")
        .parse()
        .unwrap()
}
