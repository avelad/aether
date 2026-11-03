# lr2021-iq (vendored)

`lr2021_iq`, `lr2021_iq_dev`, `lr2021_iq_tx` and `lr2021_sim` (`src/*.c`,
`include/*.h`) from [lr2021-sdr](https://github.com/SAMS0N1TE/lr2021-sdr) at
commit `4812359da3ddc73a5b25339eeae914c2393ba773`, unmodified. MIT (`LICENSE`), copyright SAMS0N1TE; the
notice stays with these files. `lr2021_sim` is built into the host tests only.

`pram/` is lr2021-sdr's `third_party/lr2021-re/firmware/pram` at the same
commit, unmodified: the Patch RAM program for the LR2021's own CPU (on-chip
sweep and FFT) by [lr2021-re](https://github.com/beala/lr2021-re), its sources
and the checked-in `pram.bin` built from them. MIT (`pram/LICENSE`),
copyright Alex Beal. Rebuilding it needs that project's ARC toolchain.

Re-sync with `tools/vendor-lr2021-iq.sh`.
