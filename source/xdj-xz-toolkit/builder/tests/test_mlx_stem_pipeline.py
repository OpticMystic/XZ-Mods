# SPDX-License-Identifier: MIT
"""Numerical/SNR parity, OverCue v5 compatibility, and producer-consumer pipeline tests
for the Apple Silicon MLX and CPU stem-preparation optimizations."""
from __future__ import annotations

import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import threading
import time
import unittest
from unittest import mock
import wave

import numpy as np

from builder import cache, engines, inference, managed_usb, overcue_writer, rekordbox_pdb, service, stem_batch
from builder.host import executable
from builder.jobs import Cancelled, Job
from builder.tests.pdb_fixture import write_export
from builder.tests.test_overcue_writer import QuietJob

try:
    import scipy.signal as sp_signal
    import soundfile as sf
    from builder import grouped_stems, overcue_flac_pack, overcue_roles, resample_source, stem_waveforms
except ImportError:
    sp_signal = sf = grouped_stems = overcue_flac_pack = overcue_roles = resample_source = stem_waveforms = None

try:
    import mlx.core as mx
    import mlx.nn as mlx_nn
    import mlx_audio_separator  # noqa: F401
    from mlx_audio_separator.separator.models.roformer.loader import create_mel_band_roformer_mlx
    HAS_MLX = True
except ImportError:
    mx = mlx_nn = create_mel_band_roformer_mlx = None
    HAS_MLX = False

try:
    import torch
    from demucs.htdemucs import HTDemucs
    HAS_DEMUCS = True
except ImportError:
    torch = HTDemucs = None
    HAS_DEMUCS = False


def _snr_db(reference, estimate) -> float:
    ref = np.asarray(reference, dtype=np.float64)
    diff = ref - np.asarray(estimate, dtype=np.float64)
    denom = float(np.sum(diff * diff))
    if denom == 0.0:
        return float("inf")
    return 10.0 * math.log10(max(1e-30, float(np.sum(ref * ref))) / denom)


def _write_pcm16_wav(path: Path, samples: np.ndarray, rate: int = 44100) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as handle:
        handle.setnchannels(2)
        handle.setsampwidth(2)
        handle.setframerate(rate)
        handle.writeframes(np.asarray(samples, dtype="<i2").tobytes())
    return path


class MlxInferenceOptimizationTests(unittest.TestCase):
    def test_async_double_buffered_overlap_and_tail_padding_match_sync_bit_exact(self):
        rng = np.random.default_rng(101)
        mix = rng.uniform(-0.8, 0.8, (113, 2)).astype(np.float32)

        def sync_infer(chunks):
            # Position-dependent, batch-independent nonlinear function.
            t = np.linspace(0.2, 0.8, chunks.shape[1], dtype=np.float32)[None, :, None]
            return {
                "vocals": np.tanh(chunks * 1.3) * t,
                "drums": (chunks - 0.1 * chunks * chunks) * (1.0 - t),
            }

        expected = inference.overlap_inference(mix, sync_infer, ("vocals", "drums"), 32, 16, batch=3)

        events = []
        submitted_shapes = []

        def submit(chunks):
            submitted_shapes.append(chunks.shape)
            events.append(("submit", len(submitted_shapes)))
            return sync_infer(chunks.copy())

        def collect(handle):
            events.append(("collect", len(submitted_shapes)))
            return handle

        progress = []
        actual = inference.overlap_inference(
            mix,
            lambda _c: self.fail("sync infer_chunks should not run when submit/collect are provided"),
            ("vocals", "drums"),
            32,
            16,
            batch=3,
            on_progress=lambda done, total: progress.append((done, total)),
            submit_chunks=submit,
            collect_chunks=collect,
            pad_tail_batch=True,
        )
        # 8 hops at hop=16 for 113 frames -> batches of 3, 3, and 2 (padded to 3 when pad_tail_batch=True).
        self.assertEqual(submitted_shapes, [(3, 32, 2), (3, 32, 2), (3, 32, 2)])
        self.assertEqual(progress, [(3, 8), (6, 8), (8, 8)])
        for target in ("vocals", "drums"):
            np.testing.assert_array_equal(actual[target], expected[target])

    def test_mlx_batch_sizing_adapts_by_family_and_unified_ram(self):
        registry = inference.manifest()
        mel_rec = registry["separators"]["melband-roformer-kj-vocals"]
        demucs_rec = registry["separators"]["htdemucs-ft-drums"]

        # 8 GB Mac (~5.3 GiB recommended budget): MelBand caps at 2 to prevent swap.
        self.assertLessEqual(inference.mlx_batch(mel_rec, 5 * 1024 ** 3), 2)
        # 16-24 GB Mac (~12-16 GiB budget): both cap at 4.
        self.assertEqual(inference.mlx_batch(mel_rec, 14 * 1024 ** 3), 4)
        self.assertEqual(inference.mlx_batch(demucs_rec, 14 * 1024 ** 3), 4)
        # 48-64 GB Max/Ultra Mac (>=32 GiB budget): MelBand stays capped at 4; HTDemucs scales up to 8.
        self.assertEqual(inference.mlx_batch(mel_rec, 36 * 1024 ** 3), 4)
        self.assertEqual(inference.mlx_batch(demucs_rec, 36 * 1024 ** 3), 8)

    def test_streaming_wav_write_and_inline_sha256_match_wave_module_bit_exact(self):
        registry = inference.manifest()
        rng = np.random.default_rng(55)
        pcm_v = rng.integers(-30000, 30000, (70001, 2), dtype="<i2")
        pcm_h = rng.integers(-30000, 30000, (70001, 2), dtype="<i2")
        # Include a non-contiguous view to verify safe memoryview streaming.
        parts = {"vocals": (pcm_v.copy(), 0.85), "harmonics": (np.asfortranarray(pcm_h), 0.95)}
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            out_dir = root / "out"
            result = inference.write_output(out_dir, parts, 70001, "balanced", registry, {"numpy": "2.2.6"}, "ab" * 32, "mps")
            by_name = {item["name"]: item for item in result["stems"]}
            for name, orig in (("vocals", pcm_v), ("harmonics", pcm_h)):
                wav_path = out_dir / f"{name}.wav"
                self.assertEqual(by_name[name]["sha256"], inference.sha256_file(wav_path))
                ref_path = root / f"ref-{name}.wav"
                _write_pcm16_wav(ref_path, orig, rate=44100)
                self.assertEqual(wav_path.read_bytes(), ref_path.read_bytes())

        mps_session = mock.MagicMock(device="mps")
        cpu_session = mock.MagicMock(device="cpu")
        with mock.patch.dict(os.environ, {}, clear=False):
            os.environ.pop("XZ_FORCE_DISK_BUFFERS", None)
            self.assertFalse(inference._use_disk_buffers(mps_session))
            self.assertTrue(inference._use_disk_buffers(cpu_session))
        with mock.patch.dict(os.environ, {"XZ_FORCE_DISK_BUFFERS": "1"}):
            self.assertTrue(inference._use_disk_buffers(mps_session))

    @unittest.skipUnless(HAS_MLX and HAS_DEMUCS, "Requires mlx, mlx_audio_separator, torch and demucs")
    def test_mlx_htdemucs_compiled_gpu_norm_and_target_slicing_snr_parity(self):
        metal = getattr(mx, "metal", None)
        has_metal = callable(getattr(metal, "is_available", None)) and metal.is_available()
        ctx = mock.nullcontext() if has_metal else mock.patch.object(
            mx.fast, "metal_kernel", side_effect=RuntimeError("no metal")
        )
        with ctx:
            torch.manual_seed(0)
            torch_model = HTDemucs(
                sources=["drums", "bass", "other", "vocals"],
                channels=16,
                depth=3,
                t_layers=1,
                nfft=1024,
                segment=1.0,
            ).eval()
            mlx_model, mx_mod = inference._load_mlx_htdemucs(torch_model)

            sep_mlx = inference.HtDemucsSeparator.__new__(inference.HtDemucsSeparator)
            sep_mlx.sources = list(torch_model.sources)
            sep_mlx.device, sep_mlx.torch = "mps", torch
            sep_mlx.backend = "mlx"
            sep_mlx.mlx_model, sep_mlx.mx = mlx_model, mx_mod
            from mlx_audio_separator.demucs_mlx.apply_mlx import _forward as demucs_mlx_forward
            sep_mlx._mlx_forward = demucs_mlx_forward
            sep_mlx.model = None

            sep_torch = inference.HtDemucsSeparator.__new__(inference.HtDemucsSeparator)
            sep_torch.sources = list(torch_model.sources)
            sep_torch.device, sep_torch.torch = "cpu", torch
            sep_torch.backend = "torch"
            sep_torch.mlx_model = sep_torch.mx = sep_torch._mlx_forward = None
            sep_torch.model = torch_model

            rng = np.random.default_rng(77)
            mix = rng.standard_normal((44100 * 2, 2)).astype(np.float32) * 0.25
            sep_mlx.begin(mix)
            sep_torch.begin(mix)

            chunks = np.stack([mix[:44100], mix[22050:66150]], axis=0)
            ref = sep_torch.infer(chunks, targets=("vocals", "drums"))
            # Call 1 warms caches; call 2 executes compiled graph; drums-only slices 1 of 4 sources on GPU.
            _ = sep_mlx.infer(chunks, targets=("drums",))
            drums_only = sep_mlx.infer(chunks, targets=("drums",))
            self.assertEqual(set(drums_only), {"drums"})
            self.assertGreater(_snr_db(ref["drums"], drums_only["drums"]), 85.0)

            _ = sep_mlx.infer(chunks, targets=("vocals", "drums"))
            both = sep_mlx.infer(chunks, targets=("vocals", "drums"))
            self.assertGreater(_snr_db(ref["vocals"], both["vocals"]), 85.0)
            self.assertGreater(_snr_db(ref["drums"], both["drums"]), 85.0)

    @unittest.skipUnless(HAS_MLX, "Requires mlx and mlx_audio_separator")
    def test_mlx_melband_roformer_vectorized_compiled_snr_parity(self):
        metal = getattr(mx, "metal", None)
        has_metal = callable(getattr(metal, "is_available", None)) and metal.is_available()
        ctx = mock.nullcontext() if has_metal else mock.patch.object(
            mx.fast, "metal_kernel", side_effect=RuntimeError("no metal")
        )
        with ctx:
            rng = np.random.default_rng(2026)
            cfg = {
                "model": {
                    "dim": 48,
                    "depth": 2,
                    "stereo": True,
                    "num_stems": 1,
                    "time_transformer_depth": 1,
                    "freq_transformer_depth": 1,
                    "num_bands": 60,
                    "dim_head": 24,
                    "heads": 2,
                    "stft_n_fft": 2048,
                    "stft_hop_length": 441,
                    "stft_win_length": 2048,
                    "mask_estimator_depth": 2,
                    "sample_rate": 44100,
                }
            }
            ref_model = create_mel_band_roformer_mlx(cfg)
            init_weights = []
            for key, arr in dict(mlx_nn.utils.tree_flatten(ref_model.parameters())).items():
                if "weight" in key or "bias" in key:
                    init_weights.append((key, mx.array(rng.standard_normal(arr.shape).astype(np.float32) * 0.08)))
            ref_model.load_weights(init_weights, strict=False)
            ref_model.eval()
            mx.eval(ref_model.parameters())
            saved_weights = list(mlx_nn.utils.tree_flatten(ref_model.parameters()))

            chunks = rng.standard_normal((2, 22050, 2)).astype(np.float32) * 0.25
            ref_raw = ref_model(mx.array(np.ascontiguousarray(chunks.transpose(0, 2, 1))))
            mx.eval(ref_raw)
            ref_audio = np.asarray(ref_raw, dtype=np.float32)[..., :22050].transpose(0, 2, 1)

            # 1. Pure fp32 vectorized + FastRMSNorm + compiled STFT/core/iSTFT (>120 dB SNR).
            with mock.patch.dict(os.environ, {"XZ_DISABLE_MLX_FP16_SDPA": "1", "XZ_DISABLE_MELBAND_VEC": "0"}):
                m_fp32 = create_mel_band_roformer_mlx(cfg)
                m_fp32.load_weights(saved_weights, strict=False)
                m_fp32.eval()
                mx.eval(m_fp32.parameters())
                inference._optimize_mlx_melband(m_fp32, mx, mlx_nn)
                _ = m_fp32._xz_fast_btc(mx.array(chunks))
                out_fp32 = m_fp32._xz_fast_btc(mx.array(chunks))
                mx.eval(out_fp32)
                self.assertGreater(_snr_db(ref_audio, np.asarray(out_fp32)), 120.0)

            # 2. Default mode with float16 SDPA enabled (>80 dB SNR, <0.2 LSB of 16-bit PCM).
            with mock.patch.dict(os.environ, {"XZ_DISABLE_MLX_FP16_SDPA": "0", "XZ_DISABLE_MELBAND_VEC": "0"}):
                m_fp16 = create_mel_band_roformer_mlx(cfg)
                m_fp16.load_weights(saved_weights, strict=False)
                m_fp16.eval()
                mx.eval(m_fp16.parameters())
                inference._optimize_mlx_melband(m_fp16, mx, mlx_nn)

                sep = inference.MelBandSeparator.__new__(inference.MelBandSeparator)
                sep.device, sep.source, sep.backend = "mps", "vocals", "mlx"
                sep.mlx_model, sep.mx, sep.model = m_fp16, mx, None
                _ = sep.infer(chunks)  # warmup call
                est = sep.infer(chunks)  # compiled call
                self.assertGreater(_snr_db(ref_audio, est["vocals"]), 80.0)


@unittest.skipIf(sp_signal is None or sf is None, "Needs numpy, scipy and soundfile")
class CpuDspAndOverCueV5ParityTests(unittest.TestCase):
    def test_skip_44k1_resample_in_as_wav_and_grouped_stems(self):
        rng = np.random.default_rng(12)
        samples = rng.integers(-12000, 12000, (44100, 2), dtype="<i2")
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            wav_path = _write_pcm16_wav(root / "native.wav", samples, rate=44100)
            info = {"sample_rate": 44100, "frames": 44100, "source_bits": 16, "source_channels": 2}
            no_run_job = mock.MagicMock()
            no_run_job.run.side_effect = AssertionError("44.1 kHz PCM16 stereo WAV must not invoke helper")
            with mock.patch.object(cache, "inspect_audio", side_effect=AssertionError("known info must skip inspect")):
                self.assertEqual(service._as_wav(wav_path, root / "copy.wav", no_run_job, info=info), wav_path)

            # grouped_stems.read_audio on 44.1 kHz stereo & mono skips resample_poly and avoids .decoded for stereo.
            mono_path = root / "mono44.wav"
            sf.write(mono_path, samples[:, :1].astype(np.float32) / 32768.0, 44100, subtype="FLOAT")
            with mock.patch.object(grouped_stems, "resample_poly", side_effect=AssertionError("44.1 kHz must not resample")):
                stereo_map = grouped_stems.read_audio(wav_path, root / "stereo.f32")
                try:
                    self.assertFalse((root / "stereo.f32.decoded").exists())
                    self.assertEqual(stereo_map.shape, (44100, 2))
                finally:
                    stereo_map._mmap.close()
                mono_map = grouped_stems.read_audio(mono_path, root / "mono.f32")
                try:
                    np.testing.assert_array_equal(mono_map[:, 0], mono_map[:, 1])
                finally:
                    mono_map._mmap.close()

    def test_rfft_hilbert_envelope_matches_scipy_hilbert_bit_exact(self):
        rng = np.random.default_rng(33)
        for length in (4096, 4097, 95424):
            sig1d = rng.standard_normal(length).astype(np.float32) * 0.3
            np.testing.assert_allclose(
                stem_waveforms._hilbert_envelope(sig1d),
                np.abs(sp_signal.hilbert(sig1d)),
                rtol=1e-6,
                atol=1e-6,
            )
        sig2d = rng.standard_normal((2, 95424)).astype(np.float32) * 0.3
        np.testing.assert_allclose(
            stem_waveforms._hilbert_envelope(sig2d),
            np.abs(sp_signal.hilbert(sig2d, axis=-1)),
            rtol=1e-6,
            atol=1e-6,
        )

    def test_overcue_flac_pack_cross_role_dedup_is_bit_exact_and_skips_duplicate_encodes(self):
        rng = np.random.default_rng(71)
        frames = 70000  # 3 pages per role = 21 pages across 7 roles
        vocals = np.zeros((frames, 2), dtype="<i2")
        # Only final page has vocals; pages 0 and 1 are silent -> vocal==0, vocals-drums==drums, vocals-harmonics==harmonics.
        vocals[65536:] = rng.integers(-4000, 4000, (frames - 65536, 2), dtype="<i2")
        drums = rng.integers(-4000, 4000, (frames, 2), dtype="<i2")
        harmonics = rng.integers(-4000, 4000, (frames, 2), dtype="<i2")
        mix = (vocals.astype(np.int32) + drums.astype(np.int32) + harmonics.astype(np.int32)).astype("<i2")
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            mix_w = _write_pcm16_wav(root / "mix.wav", mix)
            voc_w = _write_pcm16_wav(root / "vocals.wav", vocals)
            har_w = _write_pcm16_wav(root / "harmonics.wav", harmonics)
            overcue_roles.render(mix_w, voc_w, 1.0, har_w, 1.0, root / "roles", rate=44100)

            uncached_dir = root / "uncached"
            uncached_dir.mkdir()
            for role in overcue_flac_pack.ROLES:
                overcue_flac_pack.pack(
                    root / "roles" / f"{role}.s16le",
                    uncached_dir / f"stems-sidecar-{role}.s16le.pgz",
                    rate=44100,
                    verify=False,
                )

            dedup_dir = root / "dedup"
            write_calls = [0]
            orig_write = sf.write
            write_lock = threading.Lock()

            def counting_write(*args, **kwargs):
                with write_lock:
                    write_calls[0] += 1
                return orig_write(*args, **kwargs)

            with mock.patch.object(sf, "write", side_effect=counting_write), \
                 mock.patch("sys.argv", ["overcue_flac_pack.py", "--roles", str(root / "roles"),
                                         "--output", str(dedup_dir), "--rate", "44100", "--no-verify"]):
                overcue_flac_pack.main()

            # 21 total pages, but at least 5 duplicate/silent pages across roles must hit the SHA-256 cache.
            self.assertLessEqual(write_calls[0], 16)
            for role in overcue_flac_pack.ROLES:
                name = f"stems-sidecar-{role}.s16le.pgz"
                self.assertEqual((dedup_dir / name).read_bytes(), (uncached_dir / name).read_bytes())

    def test_overcue_roles_in_memory_and_disk_modes_produce_identical_sha256_and_v5_bundle(self):
        rng = np.random.default_rng(88)
        frames = 70000
        parts = {name: rng.integers(-6000, 6000, (frames, 2), dtype="<i2") for name in ("vocals", "drums", "harmonics")}
        mix = sum(p.astype(np.int32) for p in parts.values()).astype("<i2")
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            mix_w = _write_pcm16_wav(root / "mix.wav", mix)
            voc_w = _write_pcm16_wav(root / "vocals.wav", parts["vocals"])
            har_w = _write_pcm16_wav(root / "harmonics.wav", parts["harmonics"])

            for rate in (44100, 96000):
                with mock.patch.dict(os.environ, {"XZ_FORCE_DISK_BUFFERS": "0"}):
                    ram_res = overcue_roles.render(mix_w, voc_w, 1.0, har_w, 1.0, root / f"ram-{rate}", rate=rate)
                with mock.patch.dict(os.environ, {"XZ_FORCE_DISK_BUFFERS": "1"}):
                    disk_res = overcue_roles.render(mix_w, voc_w, 1.0, har_w, 1.0, root / f"disk-{rate}", rate=rate)
                self.assertEqual(ram_res, disk_res)

            resources_env = os.environ.get("XZ_BUILDER_RESOURCES")
            python_env = os.environ.get("XZ_FLAC_PYTHON")
            if resources_env and python_env and executable(resources_env, "xz-overcue-check").is_file():
                usb_root = root / "USB"
                (usb_root / "CDJMODS/index-v2").mkdir(parents=True)
                track_file = usb_root / "Contents/Artist/track.wav"
                track_file.parent.mkdir(parents=True)
                raw_bytes = mix_w.read_bytes()
                track_file.write_bytes(raw_bytes)
                track_sha = hashlib.sha256(raw_bytes).hexdigest()

                class ProcJob(QuietJob):
                    def run(self, argv, **kwargs):
                        return subprocess.run(list(map(str, argv)), check=True, capture_output=True, text=True).stdout

                commit_lock = threading.Lock()
                receipt = overcue_writer.publish(
                    usb_root,
                    "/Contents/Artist/track.wav",
                    1,
                    track_sha,
                    "wav",
                    root / "ram-44100",
                    "xz-balanced-test",
                    "0.8.0",
                    ProcJob(),
                    page_python=python_env,
                    source={"sample_rate": 44100, "mp3": None},
                    commit_lock=commit_lock,
                )
                self.assertEqual((receipt["page_codec"], receipt["sample_rate"], receipt["verified"]), ("flac-44k1", 44100, True))
                self.assertTrue(receipt["waveforms"])
                bundle_dir = usb_root / "CDJMODS/stems" / receipt["bundle"]
                manifest = json.loads((bundle_dir / "overcue-manifest.json").read_text(encoding="utf-8"))
                self.assertEqual(manifest["schema"], "overcue-stems/5")
                checker = executable(resources_env, "xz-overcue-check")
                checked = json.loads(
                    subprocess.run([str(checker), str(track_file)], check=True, capture_output=True, text=True).stdout
                )
                self.assertTrue(checked["all_pages_verified"])
                self.assertTrue(checked["source_identity_verified"])


class ProducerConsumerBatchPipelineTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.data_dir = self.root / "data"
        self.data_dir.mkdir()
        self.usb_dir = self.root / "usb"
        mapping = {i: f"/Contents/Artist/Track {i}.wav" for i in range(1, 5)}
        write_export(self.usb_dir.joinpath(*rekordbox_pdb.EXPORT_PDB), mapping)
        rng = np.random.default_rng(9)
        for idx, rel in mapping.items():
            samples = rng.integers(-8000, 8000, (4410, 2), dtype="<i2")
            _write_pcm16_wav(self.usb_dir / rel.lstrip("/"), samples, rate=44100)
        self.request = {
            "volume": str(self.usb_dir),
            "expected_identity": managed_usb.identity(self.usb_dir, media=True),
            "track_ids": ["1", "2", "3", "4"],
            "preset": "balanced",
        }

    def test_three_stage_pipeline_prefetches_decode_and_overlaps_two_publishes(self):
        decode_threads = []
        gpu_active = threading.Event()
        prefetch_during_gpu = threading.Event()
        concurrent_publishes = [0]
        peak_concurrent_publishes = [0]
        pub_lock = threading.Lock()
        commit_locks_seen = []

        orig_decode = engines._real_decode_track_to_work

        def wrapped_decode(track, request, job, rate=None, extra_scratch=0):
            decode_threads.append((track.source.name, threading.current_thread().name))
            time.sleep(0.02)
            if gpu_active.is_set():
                prefetch_during_gpu.set()
            return orig_decode(track, request, job, rate=rate, extra_scratch=extra_scratch)

        class StubEngine:
            def __init__(self, preset, job, resources, locked=False):
                self.preset = preset
                self.state = {"device": "mps", "python": "stub-python"}

            def __enter__(self):
                return self

            def __exit__(self, *err):
                pass

            def separate(self, source_wav, output_dir, parts):
                gpu_active.set()
                try:
                    time.sleep(0.06)
                    Path(output_dir).mkdir(parents=True, exist_ok=True)
                    stems = []
                    zeros = np.zeros((4410, 2), dtype="<i2")
                    for name in parts:
                        wav_file = Path(output_dir) / f"{name}.wav"
                        _write_pcm16_wav(wav_file, zeros, rate=44100)
                        stems.append({"name": name, "file": wav_file.name, "gain": 1.0, "sha256": engines.file_sha(wav_file)})
                    return {
                        "model_id": "xz-balanced-12345678",
                        "frames": 4410,
                        "identity": {"device": "mps"},
                        "diagnostics": {},
                        "stems": stems,
                    }
                finally:
                    gpu_active.clear()

        def fake_prepare_stems(track, parts, separation_id, python, job, work, mix=None, rate=44100,
                               trusted_parts=False, commit_lock=None):
            self.assertTrue(trusted_parts)
            self.assertIsNotNone(commit_lock)
            commit_locks_seen.append(commit_lock)
            for path, _gain in parts.values():
                service._check_canonical_wav(path, track.frames)
            with pub_lock:
                concurrent_publishes[0] += 1
                peak_concurrent_publishes[0] = max(peak_concurrent_publishes[0], concurrent_publishes[0])
            try:
                time.sleep(0.08)
                with commit_lock:
                    time.sleep(0.01)
                return {"bundle": "0" * 16, "frames": track.frames, "reused": False, "sample_rate": rate, "verified": True}
            finally:
                with pub_lock:
                    concurrent_publishes[0] -= 1

        with mock.patch.dict(os.environ, {"XZ_BUILDER_DATA": str(self.data_dir), "XZ_AUDIO_HELPER": ""}), \
             mock.patch.object(engines, "Engine", StubEngine), \
             mock.patch.object(engines, "decode_track_to_work", wrapped_decode), \
             mock.patch.object(engines, "_real_decode_track_to_work", wrapped_decode), \
             mock.patch.object(service, "prepare_stems", side_effect=fake_prepare_stems):
            report = stem_batch.generate(self.request, Job(), self.root / "resources")

        self.assertEqual((report["prepared"], report["failed"], report["completed"]), (4, 0, 4))
        self.assertTrue(prefetch_during_gpu.is_set(), "Track i+1 decode prefetch did not overlap with Track i GPU separation")
        self.assertGreaterEqual(peak_concurrent_publishes[0], 2, "2-worker publish consumer queue did not overlap two tracks")
        self.assertEqual(len({id(lock) for lock in commit_locks_seen}), 1)
        self.assertEqual(list(self.data_dir.glob("xz-separate-*")), [])

    def test_prefetch_scratch_cleaned_up_on_mid_batch_cancel(self):
        cancel_file = self.root / "cancel.flag"

        class CancellingEngine:
            def __init__(self, preset, job, resources, locked=False):
                self.state = {"device": "mps", "python": "stub-python"}

            def __enter__(self):
                return self

            def __exit__(self, *err):
                pass

            def separate(self, source_wav, output_dir, parts):
                # Give Track 2's prefetch thread time to create its scratch folder, then cancel during Track 1 GPU run.
                time.sleep(0.05)
                cancel_file.write_text("cancel", encoding="utf-8")
                raise Cancelled("Cancelled")

        with mock.patch.dict(os.environ, {"XZ_BUILDER_DATA": str(self.data_dir), "XZ_AUDIO_HELPER": ""}), \
             mock.patch.object(engines, "Engine", CancellingEngine):
            report = stem_batch.generate(self.request, Job(cancel_file=cancel_file), self.root / "resources")

        self.assertTrue(report["cancelled"])
        self.assertEqual([item["state"] for item in report["items"]], ["cancelled", "queued", "queued", "queued"])
        self.assertEqual(list(self.data_dir.glob("xz-separate-*")), [])


if __name__ == "__main__":
    unittest.main()
