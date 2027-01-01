# SPDX-License-Identifier: MIT
"""Independent native captures and 44.1 kHz references for the worker alignment test.

NumPy FFT shifts provide fractional-frame ground truth. Conversion uses the same
float32 Kaiser/polyphase filter as builder/resample_source.py, independently of
the player. Noise, a signal limited to 9.5 kHz, and noise in 5.5–14.5 kHz exercise
three spectra; periodic carriers test ambiguity as well as the correct place.
"""
import math,struct
from pathlib import Path
import numpy as np
from scipy.signal import firwin,resample_poly
import argparse
p=argparse.ArgumentParser();p.add_argument('--out',type=Path,required=True);args=p.parse_args()
out=args.out;out.mkdir(parents=True,exist_ok=True)
for rate in (44100,48000,88200,96000):
    N=rate*2;rng=np.random.default_rng(522)
    freq=np.fft.rfftfreq(N,1/rate)
    for kind in ('noise','music','treble','near','ambiguous'):
        signal=rng.normal(0,.13,(N,2))
        spec=np.fft.rfft(signal,axis=0)
        if kind=='music':
            t=np.arange(N)/rate
            # Drifting bass, an isolated chord and percussive stereo noise; no melody or recording.
            texture=np.fft.irfft(spec,n=N,axis=0)
            bass=.18*np.sin(2*np.pi*65*t+3*np.sin(2*np.pi*1.7*t))
            chord=(.6+.4*np.sin(2*np.pi*2.3*t))*sum(.055*np.sin(2*np.pi*f*t+f*.001) for f in (220,277,330))
            percussion=(.15+.65*np.exp(-np.mod(t*4.1,1)*18))[:,None]*texture
            spec=np.fft.rfft((bass+chord)[:,None]+percussion,axis=0)
            spec[freq>9500]*=.001
        if kind=='treble':spec[(freq<5500)|(freq>14500)]*=.0001
        if kind in ('near','ambiguous'):
            spec*=.25 if kind=='near' else .001
            signal=np.fft.irfft(spec,n=N,axis=0)+.2*np.sin(2*np.pi*np.arange(N)[:,None]*375/rate+np.array([0.,.3]))
            spec=np.fft.rfft(signal,axis=0)
        original=np.fft.irfft(spec,n=N,axis=0)
        factor=math.gcd(rate,44100);up,down=44100//factor,rate//factor
        win=firwin(2*10*max(up,down)+1,1/max(up,down),window=('kaiser',5)).astype(np.float32) if rate!=44100 else None
        canonical=original if rate==44100 else resample_poly(original.astype(np.float32),up,down,axis=0,window=win)
        stem=np.floor(np.clip(canonical,-1,32767/32768)*32768).astype('<i2')
        for shift,reach in (((0.,64),(13.,64),(-27.,64),(5021.,8192)) if rate==44100 else ((0.,64),(13.35,64),(-27.4,64),(0.13,64),(1.88,64),(5021.2,8192))):
            if kind in ('near','ambiguous') and shift not in (13.,13.35):continue
            shifted=np.fft.irfft(spec*np.exp(2j*np.pi*freq*shift/rate)[:,None],n=N,axis=0).astype('<f4')
            for runs in (1,7):
                if runs==7 and shift not in (13.,13.35):continue
                parts=[(rate//2+r*450,280 if runs>1 else 2048) for r in range(runs)]
                cap=np.concatenate([shifted[p:p+n] for p,n in parts]);disposition=0 if kind=='ambiguous' else 2 if kind=='near' else 1
                path=out/f'{rate}-{kind}-{shift:g}-{runs}.bin'
                with path.open('wb') as f:
                    f.write(struct.pack('<4sIIIdIII',b'R3A1',rate,len(stem),runs,shift,disposition,8192 if kind in ('near','ambiguous') else reach,len(cap)))
                    at=0
                    for pos,n in parts:f.write(struct.pack('<qII',pos,at,n));at+=n
                    f.write(cap.tobytes());f.write(stem.tobytes())
                if kind=='noise' and shift==0:
                    data=bytearray(path.read_bytes());other=np.random.default_rng(991).integers(-7000,7000,stem.shape,dtype='<i2')
                    data[-stem.nbytes:]=other.tobytes();struct.pack_into('<I',data,24,0)
                    (out/f'{rate}-wrong.bin').write_bytes(data)
