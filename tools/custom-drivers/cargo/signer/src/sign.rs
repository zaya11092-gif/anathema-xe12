use base64::Engine;
fn main() {
    let mut a = std::env::args().skip(1);
    let key_b64 = a.next().expect("usage: sign PRIVATE_KEY_B64 FILE [--out SIG]");
    let file = a.next().expect("file");
    let out = std::env::args().position(|x| x == "--out").and_then(|i| std::env::args().nth(i + 1));
    let raw = base64::engine::general_purpose::STANDARD.decode(key_b64.trim()).expect("bad key");
    let sk = ed25519_dalek::SigningKey::from_bytes(&raw.try_into().expect("32 bytes"));
    let text = std::fs::read(&file).expect("read");
    use ed25519_dalek::Signer;
    let sig = sk.sign(&text);
    let sig_b64 = base64::engine::general_purpose::STANDARD.encode(sig.to_bytes());
    match out {
        Some(ref p) => { std::fs::write(p, &sig_b64).unwrap(); println!("signed {} -> {}", file, p); }
        None => println!("{}", sig_b64),
    }
}
