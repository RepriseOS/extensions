"""Sign or verify the exact bytes of catalog-v2.json using OpenSSL 3 and Ed25519."""

import argparse
import os
import subprocess
from pathlib import Path

from catalog_v2 import INDEX


def openssl(*args, key):
    return subprocess.run(
        ["openssl", *args], input=key.encode(), check=True, capture_output=True
    ).stdout


def verify(index, signature, public_key):
    der = openssl("pkey", "-pubin", "-outform", "DER", key=public_key)
    if len(der) != 44 or not der.startswith(bytes.fromhex("302a300506032b6570032100")):
        raise ValueError("catalog public key must be Ed25519")
    if signature.stat().st_size != 64:
        raise ValueError("invalid Ed25519 signature length")
    openssl(
        "pkeyutl",
        "-verify",
        "-rawin",
        "-pubin",
        "-inkey",
        "/dev/stdin",
        "-in",
        index,
        "-sigfile",
        signature,
        key=public_key,
    )


def sign(index, signature, public_key, private_key):
    signed = openssl(
        "pkeyutl",
        "-sign",
        "-rawin",
        "-inkey",
        "/dev/stdin",
        "-in",
        index,
        key=private_key,
    )
    tmp = signature.with_suffix(".tmp")
    try:
        tmp.write_bytes(signed)
        verify(index, tmp, public_key)
        tmp.replace(signature)
    finally:
        tmp.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=["verify", "sign"])
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    index = args.directory / INDEX
    signature = args.directory / (INDEX + ".sig")
    public_key = os.environ["CATALOG_PUBLIC_KEY"]
    if args.mode == "sign":
        sign(index, signature, public_key, os.environ.pop("CATALOG_SIGNING_KEY"))
    else:
        verify(index, signature, public_key)


if __name__ == "__main__":
    main()
