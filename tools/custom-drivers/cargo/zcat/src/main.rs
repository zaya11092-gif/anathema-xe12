use std::io::Read;
fn main() {
    let mut a = std::env::args().skip(1);
    let src = a.next().unwrap();
    let dst = a.next().unwrap();
    let f = std::fs::File::open(&src).unwrap();
    let mut dec = ruzstd::StreamingDecoder::new(std::io::BufReader::new(f)).unwrap();
    let mut out = std::fs::File::create(&dst).unwrap();
    std::io::copy(&mut dec, &mut out).unwrap();
    println!("ok");
}
