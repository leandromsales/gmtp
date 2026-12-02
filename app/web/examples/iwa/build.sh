#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Assemble the IWA directory and (optionally) sign it as a Signed Web Bundle.
# Zero cost: uses a locally generated ed25519 key. NEVER commit the private key.
#   ./build.sh            -> assemble dist/ (unsigned; use with dev-mode proxy install)
#   SIGN=1 ./build.sh     -> also create dist/gmtp-iwa.swbn with `npx wbn-sign` (needs node + network once)
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out="$here/dist"
rm -rf "$out"; mkdir -p "$out/transports"
cp "$here/index.html" "$here/main.js" "$here/worker.js" "$here/manifest.webmanifest" "$out/"
cp "$here/../../src/gmtp-wire.mjs" "$out/"
cp "$here/../../src/transports/common.mjs" "$here/../../src/transports/directsockets.mjs" "$out/transports/"
# main.js imports ./gmtp-wire.mjs; transports import ../gmtp-wire.mjs -> both resolve inside dist/.
echo "assembled $out"
if [ "${SIGN:-0}" = 1 ]; then
  key="${IWA_KEY:-$HOME/.gmtp-iwa/ed25519.pem}"
  if [ ! -f "$key" ]; then mkdir -p "$(dirname "$key")"; openssl genpkey -algorithm ed25519 -out "$key"; chmod 600 "$key"; echo "generated $key (keep it secret, back it up)"; fi
  npx --yes wbn --dir "$out" --baseURL "isolated-app://" --output "$out/unsigned.wbn" --primaryURL "/"
  npx --yes wbn-sign -i "$out/unsigned.wbn" -k "$key" -o "$out/gmtp-iwa.swbn"
  echo "signed bundle: $out/gmtp-iwa.swbn"
fi
