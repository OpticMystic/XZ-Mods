"""Writes the live stems test fixture with FLAC pages at 44.1 kHz encoded by libsndfile (Python `soundfile`),
exactly as the XZ Mods app's live stems server and its prepared 44.1 kHz stems encode them
(builder/live_stems_worker.py, builder/overcue_flac_pack.py).

    python make_libsndfile_fixture.py FOLDER       needs numpy and soundfile; FOLDER must not exist

verify_live_stems.py --libsndfile-fixture FOLDER then runs the store and whole-chain tests on it. The two steps
are separate because the test machine (WSL) need not have soundfile, and the encoder is the point."""
import io
import sys
from pathlib import Path

import numpy as np
import soundfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from verify_overcue import fixture  # noqa: E402
from flac_fixture import repack  # noqa: E402


def libsndfile_flac(raw, rate):
    stream = io.BytesIO()
    soundfile.write(stream, np.frombuffer(raw, dtype='<i2').reshape(-1, 2), rate, format='FLAC', subtype='PCM_16')
    return stream.getvalue()


def main():
    root = Path(sys.argv[1])
    source, bundle, _, _ = fixture(root, signal=True)
    repack(source, bundle, rate=44100, encode=libsndfile_flac)
    print(f'{source} with libsndfile {soundfile.__libsndfile_version__} pages')


if __name__ == '__main__':
    main()
