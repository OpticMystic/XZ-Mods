/* For a real MP3: dr_mp3's LAME delay/padding as deck 3/4's decoder sees them, and how far apart the trimmed (0.6.0)
   and untrimmed (r109) decodes are at 60 s, by cross-correlation of 1 s. Usage: mp3_trim_diff <file.mp3> */
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "audio/stem_media.h"
#define N 44100
#define L 4000
int main(int argc, char **argv) {
    static float a[(N + 2 * L) * 2], b[N * 2];
    struct xz_stem_media *t = xz_stem_media_open(argv[1], 0), *u = xz_stem_media_open(argv[1], 1);
    if (!t || !u) { puts("cannot open"); return 1; }
    long at = 60L * 44100;
    xz_stem_media_read(t, at - L, N + 2 * L, a);
    xz_stem_media_read(u, at, N, b);
    double best = -1; long lag = 0;
    for (long k = -L; k <= L; k++) {
        double s = 0;
        for (long i = 0; i < N; i += 2) s += a[2 * (i + L + k)] * b[2 * i];
        if (s > best) { best = s; lag = k; }
    }
    printf("%s: frames trimmed %llu untrimmed %llu; untrimmed audio at 60 s = trimmed audio %+ld frames (%+.2f ms)\n",
           argv[1], (unsigned long long)xz_stem_media_frames(t), (unsigned long long)xz_stem_media_frames(u), lag, lag / 44.1);
    return 0;
}
