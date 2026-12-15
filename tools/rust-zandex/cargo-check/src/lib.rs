use serde::{Deserialize, Serialize};
use zmacro::Hello;

#[derive(Serialize, Deserialize, Debug, PartialEq, Hello)]
pub struct Point {
    pub x: i32,
    pub y: i32,
    pub name: String,
}

pub fn round_trip(p: &Point) -> Point {
    let text = serde_json::to_string(p).unwrap();
    serde_json::from_str(&text).unwrap()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn json_round_trip() {
        let p = Point { x: 3, y: -4, name: "zandex".into() };
        assert_eq!(round_trip(&p), p);
    }

    #[test]
    fn derive_macro() {
        assert_eq!(Point::hello(), "hello from Point");
    }

    #[test]
    fn threads_in_tests() {
        let h: Vec<_> = (0..4).map(|i| std::thread::spawn(move || i * 2)).collect();
        assert_eq!(h.into_iter().map(|h| h.join().unwrap()).sum::<i32>(), 12);
    }

    #[test]
    #[should_panic(expected = "boom")]
    fn panics_are_caught() {
        panic!("boom");
    }
}
