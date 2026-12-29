/* SPDX-License-Identifier: MIT */
/* A player as the unit's: not position-independent, and it lists the library's function it calls with the address of its own stub
 * (here because that address is kept in a variable; the unit's linker did so for every import). See test_long_ring_bind.c. */
long snd_pcm_writei(void *pcm, const void *sound, unsigned long frames);
long (*kept)(void *, const void *, unsigned long) = snd_pcm_writei;
int main(void) { return snd_pcm_writei(0, 0, 64) == 64 && kept(0, 0, 64) == 64 ? 0 : 1; }
