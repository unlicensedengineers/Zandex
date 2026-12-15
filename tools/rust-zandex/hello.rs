// Compiled by rustc inside Zandex (tools/rust-zandex/run-rustc-check.sh).
fn main() {
    let args: Vec<String> = std::env::args().collect();
    let sum: u64 = (1..=100u64).map(|n| n * n).sum();
    println!("[zrustc] built by rustc inside Zandex: os {} args {} sum {}", std::env::consts::OS, args.len(), sum);
}
