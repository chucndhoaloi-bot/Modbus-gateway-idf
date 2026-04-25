# `keys/` — Secure Boot v2 signing key

This folder is referenced by `CONFIG_SECURE_BOOT_SIGNING_KEY` in
`sdkconfig.defaults`. **Generate the key locally — do NOT commit it.**

## Generate (one time)

```bash
cd keys
espsecure.py generate_signing_key --version 2 --scheme ecdsa256 \
             secure_boot_signing_key.pem
espsecure.py extract_public_key --version 2 \
             --keyfile secure_boot_signing_key.pem secure_boot_pubkey.pem
```

You may commit `secure_boot_pubkey.pem` (public is fine) so other team
members or CI can verify locally without the private key.

## CI / build server

Provide the private key via a secret:

```bash
echo "$SECURE_BOOT_KEY" > keys/secure_boot_signing_key.pem
chmod 600 keys/secure_boot_signing_key.pem
idf.py build
```

## Backup

Losing this key after burning Secure Boot v2 eFuse on a fleet =
**no more firmware updates ever**. Keep at least 2 offline copies:

* USB stick in a sealed envelope, signed/dated.
* Hardware security module (YubiHSM, AWS KMS Custom Key Store, etc.).

See `docs/phase_B2_signed_ota.md` §7 for the full warning.
