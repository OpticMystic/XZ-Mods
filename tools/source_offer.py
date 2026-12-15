"""Generate the written corresponding-source offer shipped inside resources/licenses/."""
from pathlib import Path

DEFAULT_REPOSITORY = 'https://github.com/OpticMystic/XZ-Mods'

ARCHIVE_ASSETS = (
    ('runtime/source.zip', 'XZ-Mods-{version}-source.zip',
     'libxz-mods.so, libxz-receiver.so, runtime tools, and native helper sources'),
    ('licenses/xz-hub-source.tar.gz', 'xz-hub-source.tar.gz',
     'Quad USB hub bridge and kernel module (GPL-2.0)'),
    ('licenses/xz-network-client-source.tar.gz', 'xz-network-client-source.tar.gz',
     'BusyBox udhcpc / network client helpers (GPL-2.0)'),
    ('licenses/source/xz-link-peer-source.tar.gz', 'xz-link-peer-source.tar.gz',
     'Ableton Link peer helper (GPL-2.0+)'),
)


def build_source_offer(*, version, source_commit, repository=DEFAULT_REPOSITORY, archives=None):
    """Return LF-normalized text of resources/licenses/SOURCE-OFFER.txt."""
    repo = (repository or DEFAULT_REPOSITORY).rstrip('/')
    ver = version or '0.0.0'
    commit = source_commit or 'unknown'
    digests = dict(archives or {})
    tag_url = f'{repo}/releases/tag/v{ver}'
    download_base = f'{repo}/releases/download/v{ver}'

    lines = [
        'XZ Mods Written Source Code Offer',
        '=================================',
        '',
        f'Product: XZ Mods {ver}',
        f'Source commit: {commit}',
        f'Source repository: {repo}',
        f'Desktop app and USB builder sources: {repo}/tree/v{ver}',
        f'Release archives: {tag_url}',
        '',
        'Written Offer (GPL-2.0 Section 3(b) / LGPL / MPL-2.0)',
        '-----------------------------------------------------',
        'OpticMystic offers to provide any third party, for a period of at least',
        'three (3) years from the date of distribution of this release, a complete',
        'machine-readable copy of the corresponding source code for the copyleft',
        'components included in XZ Mods (under the GNU GPL v2, GNU LGPL, and Mozilla',
        'Public License 2.0), for no more than the cost of physically performing',
        'source distribution.',
        '',
        'To request the corresponding source code or report an archive issue, open',
        f'an issue at {repo}/issues naming version {ver} ({commit}).',
        '',
        'Corresponding Source Archives Hosted With This Release',
        '------------------------------------------------------',
    ]
    for _key, template, desc in ARCHIVE_ASSETS:
        asset = template.format(version=ver)
        digest = digests.get(_key) or digests.get(asset)
        lines.append(f'- {asset}: {desc}')
        lines.append(f'  URL: {download_base}/{asset}')
        if digest:
            lines.append(f'  SHA-256: {digest}')
    for name in sorted(digests):
        known_keys = {k for k, _, _ in ARCHIVE_ASSETS} | {t.format(version=ver) for _, t, _ in ARCHIVE_ASSETS}
        if name not in known_keys:
            lines.append(f'- {name}: SHA-256 {digests[name]}')
    lines.extend([
        '',
        'Bundled Notices and Runtime Dependencies',
        '----------------------------------------',
        'All third-party license texts, dependency notices (resources/licenses/dependencies/),',
        'certifi root certificates/Python module, pycdlib Python sources, and',
        'inflate64-1.0.4.tar.gz (when included in release bundles) remain inside',
        'this application package under resources/licenses/.',
        '',
    ])
    return '\n'.join(lines)


def write_source_offer(output_path, *, version, source_commit, repository=DEFAULT_REPOSITORY, archives=None):
    path = Path(output_path)
    path.parent.mkdir(parents=True, exist_ok=True)
    text = build_source_offer(
        version=version,
        source_commit=source_commit,
        repository=repository,
        archives=archives,
    )
    path.write_bytes(text.encode('utf-8'))
    return path
