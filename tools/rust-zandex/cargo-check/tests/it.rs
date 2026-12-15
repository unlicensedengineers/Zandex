use zcheck::{round_trip, Point};

#[test]
fn integration() {
    let p = Point { x: 1, y: 2, name: "it".into() };
    assert_eq!(round_trip(&p).name, "it");
}
