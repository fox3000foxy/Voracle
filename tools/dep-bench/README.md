# Dependency benchmarks (2.6.0 phase 2, reproducible)

Isolated benches used for the dependency evaluation in
`phase2-report.md` (Addendum 4). Nothing here is linked into shipped
binaries; build/run manually:

    # resampling: libsamplerate SRC_SINC_FASTEST vs windowed-sinc candidates
    g++ -std=c++20 -O3 -o resamp-bench resamp-bench.cpp -lsamplerate -lm
    ./resamp-bench

    # ZIP inflate: zlib vs miniz (public domain) on weights-shaped data
    # (needs miniz.h/miniz.c/miniz_tdef.* /miniz_tinfl.* /miniz_zip.* /
    #  miniz_common.h fetched next to zip-bench.c, see phase2 report)
    gcc -O2 -o zip-bench zip-bench.c miniz.c miniz_tdef.c miniz_tinfl.c miniz_zip.c -lz -lm
    ./zip-bench

    # Linux backends: PulseAudio (pipewire-pulse null sink) vs ALSA null vs hw:0
    # 10 s of 48 kHz mono float32 in 10 ms frames.
    g++ -std=c++20 -O2 -o backend-bench backend-bench.cpp -lpulse-simple -lpulse -lasound -lm
    ./backend-bench voracle_null

    # real-library builds (Addendum 5): SpeexDSP dev headers + r8brain
    # sources fetched isolated; libdeflate dev package isolated.
    g++ -std=c++20 -O3 -I<speex-include> -I<r8brain-src> -o resamp-real \
      resamp-real.cpp <speexdsp.so> -lsamplerate -lm
    g++ -std=c++20 -O2 -I<libdeflate-include> -o pack-bench \
      pack-bench.cpp <libdeflate.a> -lz -lm
    ./pack-bench /path/to/Official-Flamingo-Pack.zip
