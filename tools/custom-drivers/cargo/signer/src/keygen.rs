use base64::Engine;
fn main() {
    let mut cs = rand::rngs::OsRng;
    let sk = ed25519_dalek::SigningKey::generate(&mut cs);
    println!("private (base64): {}", base64::engine::general_purpose::STANDARD.encode(sk.to_bytes()));
    println!("public  (base64): {}", base64::engine::general_purpose::STANDARD.encode(sk.verifying_key().to_bytes()));
}
