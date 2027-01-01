# Patches

## `virglrenderer-android-egl.patch`

Verbatim copy of `android/virgl.patch` from
[abhishek-raj/uml-android](https://github.com/abhishek-raj/uml-android) at
commit `cdcdfc9ecf186b6cae02a4975e429781590bc15d`, SHA256
`e48a5d2e8939953911c1756301b71cf61a9dd53ffc1ccbd9ee4d535e5140a27b`.

`scripts/fetch-deps.sh` verifies that the fetched upstream file has the same
hash as this copy. `scripts/build-android.sh` applies it once with `patch -p1`
to virglrenderer commit `ca50e008863837e094747a69974dde3ae148aeaa` (1.3.0).

It links libepoxy as a static subproject, uses Android's default EGL display
without GBM, disables the Adreno dual-source-blend and implicit-MSAA features,
and enables integer shader inputs for GLES. No local changes have been added to
the patch in this round. See `THIRD_PARTY_LICENSES.md` for the upstream
licensing status of the helper files.
