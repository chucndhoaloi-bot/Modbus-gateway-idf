#!/usr/bin/env bash
# Regenerate the self-signed TLS cert + private key for the web UI.
#
# CHANGE the CN / SAN to match your actual gateway hostname / IP, then:
#   bash regen.sh && idf.py build flash
#
# For production fleets, do NOT commit server.key — see Phase E for
# per-device runtime cert generation.

set -euo pipefail
cd "$(dirname "$0")"

CN="${CN:-modbus-gw.local}"
ORG="${ORG:-Hoa Loi}"
COUNTRY="${COUNTRY:-VN}"
IP="${IP:-192.168.1.50}"
DAYS="${DAYS:-3650}"

openssl ecparam -name prime256v1 -genkey -noout -out server.key
openssl req -new -x509 -key server.key -out server.crt -days "${DAYS}" \
        -subj "/CN=${CN}/O=${ORG}/C=${COUNTRY}" \
        -addext "subjectAltName=DNS:${CN},IP:${IP}"

echo "Wrote server.key + server.crt:"
openssl x509 -in server.crt -noout -subject -issuer -dates -ext subjectAltName
