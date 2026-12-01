# KISS FFT

Complex C FFT subset of KISS FFT 131.1.0, commit
`8f47a67f595a6641c566087bf5277034be64f24d`:
https://github.com/mborgerding/kissfft/tree/8f47a67f595a6641c566087bf5277034be64f24d

Vendored source is unchanged except for trailing whitespace normalization in
`kiss_fft.h`.

Copyright (c) 2003-2010 Mark Borgerding. BSD-3-Clause; retain COPYING and
LICENSES/BSD-3-Clause with source and binary distributions. No Arduino, SIMD,
OpenMP or fixed-point options are enabled. Uses the default float scalar.
The same sources compile on ESP-IDF 5.5.6 (ESP32) and the host test compiler.
Only power-of-two, out-of-place transforms are used, so no allocation occurs
inside an FFT. Plans and buffers are allocated once at sensor startup.
