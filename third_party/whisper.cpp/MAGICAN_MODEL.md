# AU2.voice.38 model pin

- Model: `ggml-base.en.bin` (English base model)
- Publisher/repository: `ggerganov/whisper.cpp`
- Immutable public revision: `fb5ed9369c26eaf08392504d8446da431e0fffb9`
- URL: `https://huggingface.co/ggerganov/whisper.cpp/resolve/fb5ed9369c26eaf08392504d8446da431e0fffb9/ggml-base.en.bin`
- Upstream reported file size: 147,964,211 bytes (148 MB)
- SHA-256: `a03779c86df3323075f5e796cb2ce5029f00ec8869eee3fdfb897afe36c6d002`
- Downloader ceiling selected for the owner's ~150 MB artifact: 160 MiB

The hash and size are published on the Hugging Face file page for this exact
revision. The model is not vendored or checked in. The pinned HTTPS `/resolve/`
URL redirects this artifact to `us.aws.cdn.hf.co`; only HTTPS redirects to
`huggingface.co` and that exact verified CDN host are allowed. Every redirect
must strip authorization, cookie, and proxy-authorization headers. The
downloader also enforces the byte ceiling while streaming, verifies SHA-256
before install, and atomically replaces the per-device file. No credentials
are required.

The runtime source target is in `BUILD.gn`, but has not been built or linked
to an application transcription caller. The native
`window.magicanHost.whisperModel` downloader/manager is implemented on the
separate host branch.
