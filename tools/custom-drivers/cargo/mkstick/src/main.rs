use anathema_setup::fat32::{self, FileSpec};
use anathema_setup::gpt::{self, PartitionData, PartitionSpec};
use std::fs;
use std::path::Path;

fn walk(base: &Path, rel: &str, files: &mut Vec<(String, Vec<u8>)>) {
    let dir = if rel.is_empty() { base.to_path_buf() } else { base.join(rel) };
    for e in fs::read_dir(&dir).unwrap() {
        let e = e.unwrap();
        let name = e.file_name().to_string_lossy().to_string();
        let p = if rel.is_empty() { name.clone() } else { format!("{rel}/{name}") };
        if e.file_type().unwrap().is_dir() {
            walk(base, &p, files);
        } else {
            files.push((p, fs::read(e.path()).unwrap()));
        }
    }
}

fn main() {
    let dir = std::env::args().nth(1).expect("usage: mkstick FILES_DIR OUT.img TOTAL_SECTORS");
    let out = std::env::args().nth(2).expect("out");
    let total: u64 = std::env::args().nth(3).expect("total sectors").parse().unwrap();

    let mut files = Vec::new();
    walk(Path::new(&dir), "", &mut files);
    files.sort();
    // case-insensitive duplicate guard (Windows filesystems merge names)
    let mut seen = std::collections::HashSet::new();
    files.retain(|(p, _)| seen.insert(p.to_lowercase()));
    println!("{} files", files.len());
    let specs: Vec<FileSpec> = files.iter().map(|(p, d)| FileSpec { path: p.as_str(), data: d.as_slice() }).collect();
    let esp_sectors = total - 2048 - 33 - 1;
    let esp_img = fat32::image(&fat32::build(esp_sectors, 0, "ANATHEMA", &specs).expect("fat32"), esp_sectors);
    let parts = vec![PartitionSpec { name: "ANATHEMA", type_guid: gpt::ESP_GUID, data: PartitionData::Bytes(&esp_img) }];
    let mut f = fs::File::create(&out).unwrap();
    gpt::write_gpt_image(&mut f, &parts).unwrap();
    println!("{} written (ESP {} sectors)", out, esp_sectors);
}
