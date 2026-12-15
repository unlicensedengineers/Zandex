use zcheck::Point;

fn main() {
    let p = Point { x: 7, y: 8, name: std::env::consts::OS.to_string() };
    let text = serde_json::to_string(&p).unwrap();
    println!("[zcargo] {} {}", Point::hello(), text);
}
