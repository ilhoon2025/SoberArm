#!/usr/bin/env python3
"""APK 서명 인증서 SHA-256 출력 (APK Signature Scheme v3 → v2 순, 없으면 v1 META-INF).
사용: apk_cert.py <file.apk>   →  stdout: 대문자 hex SHA-256 (인증서 DER 기준, apksigner와 동일)
"""
import hashlib, struct, sys, zipfile

V2, V3, V31 = 0x7109871A, 0xF05368C0, 0x1B93AD61
MAGIC = b"APK Sig Block 42"


def lp(buf, off):
    """uint32 길이 접두 블록"""
    n = struct.unpack_from("<I", buf, off)[0]
    return buf[off + 4: off + 4 + n], off + 4 + n


def first_cert_from_scheme(block):
    signers, _ = lp(block, 0)
    signer, _ = lp(signers, 0)
    signed_data, _ = lp(signer, 0)
    _digests, off = lp(signed_data, 0)
    certs, _ = lp(signed_data, off)
    cert, _ = lp(certs, 0)
    return cert


def from_sig_block(path):
    with open(path, "rb") as f:
        data = f.read()
    eocd = data.rfind(b"PK\x05\x06", max(0, len(data) - 65557))
    if eocd < 0:
        return None
    cd_off = struct.unpack_from("<I", data, eocd + 16)[0]
    if data[cd_off - 16: cd_off] != MAGIC:
        return None
    size = struct.unpack_from("<Q", data, cd_off - 24)[0]
    start = cd_off - size - 8
    pairs = data[start + 8: cd_off - 24]
    found, off = {}, 0
    while off + 12 <= len(pairs):
        ln, pid = struct.unpack_from("<QI", pairs, off)
        found[pid] = pairs[off + 12: off + 8 + ln]
        off += 8 + ln
    for pid in (V31, V3, V2):
        if pid in found:
            return first_cert_from_scheme(found[pid])
    return None


def from_v1(path):
    with zipfile.ZipFile(path) as z:
        for n in z.namelist():
            if n.startswith("META-INF/") and n.upper().endswith((".RSA", ".EC", ".DSA")):
                import subprocess
                der = subprocess.run(
                    ["openssl", "pkcs7", "-inform", "DER", "-print_certs"],
                    input=z.read(n), capture_output=True).stdout
                if der:
                    return subprocess.run(["openssl", "x509", "-outform", "DER"], input=der,
                                          capture_output=True).stdout or None
    return None


def main():
    p = sys.argv[1]
    cert = from_sig_block(p) or from_v1(p)
    if not cert:
        sys.exit(1)
    print(hashlib.sha256(cert).hexdigest().upper())


if __name__ == "__main__":
    main()
