//! The ports XZ Mods uses on a deck, mirrored from `source/xdj-xz-toolkit/mods/network/ports.h`.
//!
//! XZ Mods keeps its own services out of the 5000x range that Pro DJ Link and rekordbox use. Decks still on an XZ
//! Mods older than 0.6.1 listen on the legacy ports; this app only ever connects or sends to those, it never
//! listens on them.

/// TCP: VJFS frames and the other receiver messages.
pub const RECEIVER: u16 = 46705;
/// UDP: `VJDISCOVER`, answered with `VJXZ 1 <ip> <receiver port>`.
pub const DISCOVERY: u16 = 46706;
/// TCP: the read-only screen observer.
pub const SCREEN: u16 = 46710;

pub const LEGACY_RECEIVER: u16 = 50005;
pub const LEGACY_DISCOVERY: u16 = 50006;
pub const LEGACY_SCREEN: u16 = 50010;

/// Where to send `VJDISCOVER`: both broadcasts, current port first, then the port older decks listen on.
pub const DISCOVERY_TARGETS: [(&str, u16); 4] = [
    ("255.255.255.255", DISCOVERY),
    ("169.254.255.255", DISCOVERY),
    ("255.255.255.255", LEGACY_DISCOVERY),
    ("169.254.255.255", LEGACY_DISCOVERY),
];

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn current_ports_stay_out_of_the_pro_dj_link_range() {
        for port in [RECEIVER, DISCOVERY, SCREEN] {
            assert!(!(50000..=50059).contains(&port), "{port} is in the Pro DJ Link range");
            assert!(port < 49152, "{port} is in the Windows ephemeral range");
        }
    }

    #[test]
    fn ports_match_the_deck_header() {
        let header = include_str!("../../source/xdj-xz-toolkit/mods/network/ports.h");
        for (name, port) in [
            ("XZ_PORT_RECEIVER", RECEIVER),
            ("XZ_PORT_DISCOVERY", DISCOVERY),
            ("XZ_PORT_SCREEN", SCREEN),
            ("XZ_LEGACY_PORT_RECEIVER", LEGACY_RECEIVER),
            ("XZ_LEGACY_PORT_DISCOVERY", LEGACY_DISCOVERY),
            ("XZ_LEGACY_PORT_SCREEN", LEGACY_SCREEN),
        ] {
            let line = header
                .lines()
                .find(|line| line.starts_with(&format!("#define {name} ")))
                .unwrap_or_else(|| panic!("{name} missing from ports.h"));
            let value: u16 = line.split_whitespace().nth(2).unwrap().parse().unwrap();
            assert_eq!(value, port, "{name}");
        }
    }
}
