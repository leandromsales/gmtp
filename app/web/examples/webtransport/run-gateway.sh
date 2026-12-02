#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Generates a short-lived self-signed certificate valid for serverCertificateHashes (<= 14 days,
# ECDSA P-256) and prints the SHA-256 hash to paste into the client. Starts the production gateway
# once it exists (#116); until then it only prepares the certificate and prints the command.
set -eu
dir=${CERT_DIR:-./certs}; mkdir -p "$dir"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 13 \
  -subj "/CN=localhost" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1" \
  -keyout "$dir/gw.key" -out "$dir/gw.crt" 2>/dev/null
hash=$(openssl x509 -in "$dir/gw.crt" -outform der | openssl dgst -sha256 -binary | base64)
echo "certificate sha-256 (base64): $hash"
if command -v gmtp-gateway >/dev/null 2>&1; then
  exec gmtp-gateway --config "$(dirname "$0")/gateway.webtransport.toml"
fi
echo "gmtp-gateway is not installed yet (tracked in #116); config: $(dirname "$0")/gateway.webtransport.toml"
