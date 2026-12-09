# Voracle

Open-source real-time voice conversion for Android, WebAssembly and native platforms.

## Status

Private development staging. The three platform implementations are being audited before migration. No private voice assets are included.

## Architecture

- `android/`: Android client and virtual microphone integration (pending clean migration)
- `web/`: WebAssembly client (pending clean migration)
- `native/`: C++ engine and API (pending clean migration)
- `voice-factory/`: dataset-to-embedding pipeline (planned)
- `catalog/`: voice catalog metadata and validated voice profiles

## Safety gates before publication

1. Import audited source files only; never import the private Git history.
2. Remove all personal voice assets, identifiers, private paths and release artifacts.
3. Validate third-party voice licenses and compatibility with the engine's speaker embedding space.
4. Build and test Android, WebAssembly and native backends.
5. Publish only after a full tracked-file, binary and git-history audit.
