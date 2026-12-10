fn main() {
    let root = std::path::Path::new("../../shared");
    for path in ["CMakeLists.txt", "runtime", "render", "vendor"] {
        println!("cargo:rerun-if-changed=../../shared/{path}");
    }
    println!("cargo:rerun-if-changed=../../firmware/components/card_layout");
    for size in [10, 12, 14, 18, 24, 40] {
        println!("cargo:rerun-if-changed=../../firmware/components/ui/ui_font_{size}.c");
    }
    let dst = cmake::Config::new(root).profile("Release").build();
    println!(
        "cargo:rustc-link-search=native={}",
        dst.join("lib").display()
    );
    println!("cargo:rustc-link-lib=static=aqm_core");
    println!("cargo:rustc-link-lib=static=lvgl");
    tauri_build::build()
}
