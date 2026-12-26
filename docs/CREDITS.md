# XZ Mods credits and software notices

XZ Mods is created by **VJ OpticMystic**. Thank you for trying it, sharing useful
reports, and helping make more of the equipment we own.

- [XZMods.com](https://xzmods.com/) has project information.
- [Instagram @opticmysticvj](https://www.instagram.com/opticmysticvj) has updates
  and other projects. This account is linked from the
  [official OpticMystic website](https://opticmystic.live/).
- [OpticMystic.live](https://opticmystic.live/) has live VJ performances,
  original visuals, and booking information. Custom visuals are available.
- [VJ.Tools](https://vj.tools/) is the companion creative-media project.
- [XZ Mods source](https://github.com/OpticMystic/XZ-Mods) and the
  [XZ toolkit](https://github.com/OpticMystic/xdj-xz-toolkit) contain the project
  source. Use the source archive and commit identified by your particular build
  when you need to reproduce that build.

## People and projects

Thanks to the makers of the XDJ-XZ for the hardware, and to the DJs,
researchers, testers, and open-source contributors who share their work.

**Sam Leone and the OverCue team.** OverCue's
[official team page](https://overcue.gg/) identifies Sam Leone as its
founder and links his account, `@themanleone`. Thanks for OverCue and its
[published prepared-stem format](https://github.com/OverCue-gg/overcue-stems-format).
XZ Mods supports compatible prepared stems. The projects have separate
installers and compatibility requirements.

**Tratosca.** Thanks for the [XDJ-RX3 Toolkit](https://github.com/Tratosca/rx3-toolkit)
and its USB autoexec-based RX3 research and tooling. The repository's
[initial publication](https://github.com/Tratosca/rx3-toolkit/commit/4d83269e56cbf24f4788a67bc585ac59c0f0dd88)
is authored by Tratosca; its
[original README](https://github.com/Tratosca/rx3-toolkit/blob/4d83269e56cbf24f4788a67bc585ac59c0f0dd88/README.md)
describes the USB-loaded, memory-resident approach and its MPL-2.0 source.
This attribution identifies that published work, without claiming that one
person originated every technique used across the community.

**nsaintot and the cdj3k-mods contributors.** Thanks for
[CDJ3K-Mods](https://github.com/nsaintot/cdj3k-mods) and the underlying work
credited by the bundled `cdj3k-mods-LICENSE-MIT` and
`cdj3k-mods-LICENSE-APACHE` notices. Those original notices remain part of the
distribution. Credits to a related project do not imply that all of its code
is included in XZ Mods.

**Dylan Jones and pyrekordbox; v1vendi and onelibrary.** XZ Mods reads
rekordbox's Device Library Plus (`exportLibrary.db`) on the desktop and on the
XDJ-XZ with the export key and page layout documented by
[pyrekordbox](https://github.com/dylanljones/pyrekordbox) (MIT) and the
community specification at [v1vendi/onelibrary](https://github.com/v1vendi/onelibrary)
(MIT), whose rekordbox 7 sample is one of the test files. The XZ's reader
(`mods/onelib`) and its SHA-512, HMAC, PBKDF2 and AES-256 code are XZ Mods' own,
written from the published standards.

## Independent project

XZ Mods is an independent community project. It is not affiliated with,
supported, authorized, or endorsed by AlphaTheta Corporation or Pioneer DJ.
Product names identify compatible hardware and software. Trademarks, trade
names, and logos belong to their respective owners.

AlphaTheta's [trademark information](https://alphatheta.com/en/company/trademarks/)
states that Pioneer DJ and Pioneer are trademarks of PIONEER CORPORATION used
under license. Its [website terms](https://alphatheta.com/en/company/terms-of-use/)
govern the manufacturer's website material. This project does not grant rights
to manufacturer firmware, artwork, music, or other third-party material.

## Read the notices for your build

The desktop app's **About > Open license notices** action opens its local `licenses`
folder. Keep that folder and the corresponding source with redistributed
packages. This page is a readable index; it does not replace any license text,
copyright notice, source requirement, or the terms of an individual component.

The native resource staging set inspected on October 23, 2026 contains these
notices. The final desktop package can include additional dependencies.

| Component | Notice supplied with the package |
| --- | --- |
| XZ Mods and XZ toolkit | `XZ-Mods-MIT.txt`, `XZ-Toolkit-MIT.txt` |
| cdj3k-mods-derived work | `cdj3k-mods-LICENSE-MIT`, `cdj3k-mods-LICENSE-APACHE` |
| MPL-covered receiver source | `Mozilla-MPL-2.0.txt`; retain the receiver's original notice and corresponding source |
| Doom | `Doom-GPL-2.0.txt`; retain corresponding source and applicable build material |
| Barlow font, The Barlow Project Authors | `Barlow-OFL.txt`; font source and copyright accompany redistribution |
| miniz and jsmn | `miniz-MIT.txt`, `jsmn-MIT.txt` |
| SHA-256 implementation | `sha256-public-domain.txt` |
| Monocypher | `Monocypher-BSD-CC0.txt` |
| FAAD3 (AAC on decks 3 and 4, and in the desktop app's `xz-audio-helper`), Nils Schimmelmann | `FAAD3-LGPL-2.1.txt`; retain its source (`mods/audio/vendor/faad3`) with the runtime's and the helper's source |
| Python | `Python-PSF.txt` |
| OpenSSL | `OpenSSL-4.0.0-APACHE.txt` |
| uv | `uv-LICENSE-MIT`, `uv-LICENSE-APACHE` |
| Included model notices | `umxhq-mit.txt`, `demucs-mit.txt`, `msst-mit.txt`, `kj-melband-mit.txt` |
| Quad helpers and network client | `Quad-helpers-MIT.txt`, `xz-network-client-source.tar.gz` |

The Windows resource builder also gathers installed dependency notices for
pycdlib, cryptography, cffi, and PyInstaller. It copies pycdlib's Python source
for its LGPL obligations. That desktop dependency set is separate from the
native staging set above. Bundled versions and their actual notices determine
the terms; a general MIT label for XZ Mods does not relicense those components.

The source tree also retains the original dr_libs, stb, and Project Nayuki
notices. Preserve them when distributing code or binaries that include those
components. The About QR matrices are precomputed; the About renderer does not
link a new QR library. Its logo is the existing XZ Mods asset.

## Optional support

If XZ Mods is useful to you, [voluntary support on Cash App](https://cash.app/$FireAtWill42)
helps fund upkeep and future projects. All features remain available whether
you contribute or not. You choose whether to pay and how much.

GitHub Sponsors is not publicly available for this account as of October 23,
2026. A repository funding file does not activate a Sponsors account.
