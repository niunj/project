use super::*;
use std::sync::OnceLock;
pub fn table() -> &'static Value {
    static DATA: OnceLock<Value> = OnceLock::new();
    DATA.get_or_init(|| {
        serde_json::from_str(include_str!("../assets/catalog.json")).expect("embedded catalogue")
    })
}
pub fn legacy(section: &str, code: u16) -> &'static Value {
    &table()["S-57"][section][code.to_string()]
}
pub fn kind(code: u16) -> String {
    let alias = legacy("features", code)["alias"].as_str().unwrap_or("");
    static NAMES: OnceLock<BTreeMap<String, String>> = OnceLock::new();
    let m = NAMES.get_or_init(|| {
        let mut m = BTreeMap::new();
        for (k, v) in table()["S-101"]["features"].as_object().unwrap() {
            if let Some(a) = v["alias"].as_str() {
                m.entry(a.to_owned()).or_insert_with(|| k.clone());
            }
        }
        m
    });
    if alias.is_empty() {
        format!("OBJL_{code}")
    } else {
        m.get(alias).map_or(alias, String::as_str).into()
    }
}
