# FFmpeg H.264 decoder patches

[Русский](README.ru.md)

The three `ffmpeg_*.patch` files reproduce AMDFX60's changes at
[28bf16dfe7e4871490fe4ab889d1693fd799a5b0](https://github.com/AMDFX60/mib-cluster-map/tree/28bf16dfe7e4871490fe4ab889d1693fd799a5b0/tools).
They restore NEON routines with byte accesses, implement ARM32 intra deblocking,
and skip macroblock deblocking when the filter strength is zero. Apply the local
`restore-neon-dispatch.patch` first to restore the assignments in FFmpeg's ARM
initializers. The existing QNX syspage feature detection remains in place.

The donor repository uses GPL-3.0. See `COPYING.GPLv3`. The underlying FFmpeg
files retain their upstream notices. The local dispatch changes restore upstream
assignments and use the same grant as the project's QNX FFmpeg modifications.
The portable release build configures FFmpeg with `--enable-gpl --enable-version3`. The codec's custom
registry permits the H.264 decoder. The linked codec has no x264 encoder.
