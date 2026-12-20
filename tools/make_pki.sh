#!/usr/bin/env bash
# make_pki.sh - self-contained code-signing PKI for the odin bring-up, plus
# re-signing of the 40 Qualcomm driver catalogs with it.
#
# Why this exists
# ---------------
# The catalogs under win25-work/qc8350-drivers ship signed by:
#     leaf  CN=Windows On Andromeda KMCI Codesigning
#       <-  CN=Windows On Andromeda Production PCA 2023
#         <-  CN=Windows On Andromeda CA
#           <-  CN=Windows On Andromeda Root   <- not distributed anywhere
# so SetupAPI/WinVerifyTrust fails with 0x800b0109/0x800b010a and raises the
# publisher prompt, which hard-freezes this machine (no input devices, and the
# prompt lands on the Winlogon desktop).
#
# We hold no key for that chain, so we mint our own and re-sign.  Only the
# signature blob is replaced: the CTL (member hashes) is byte-identical, so the
# INF/SYS files stay valid - see the ctl check in resign_cats.sh.
#
# Validity starts 2020-01-01 on purpose: the phone RTC runs ~10 h behind and
# certs dated "now" come out with notBefore in the device's future, which the
# chain engine reports as CERT_E_EXPIRED (0x800b0101).  That cost a round.
set -euo pipefail
cd "$(dirname "$0")/.."

PKI=pki
CA=$PKI/ca
START=200101000000Z      # 2020-01-01
END=450101000000Z        # 2045-01-01

rm -rf "$PKI"
mkdir -p "$CA/newcerts"
: > "$CA/index.txt"
echo 1000 > "$CA/serial"
umask 077

cat > "$PKI/ca.cnf" <<EOF
[ca]
default_ca = CA_default

[CA_default]
dir              = ./$CA
database         = \$dir/index.txt
new_certs_dir    = \$dir/newcerts
serial           = \$dir/serial
default_md       = sha256
policy           = policy_any
email_in_dn      = no
unique_subject   = no
copy_extensions  = none
certificate      = ./$PKI/root.pem
private_key      = ./$PKI/root.key

[policy_any]
commonName             = supplied
organizationName       = optional
organizationalUnitName = optional

[v3_ca]
basicConstraints       = critical,CA:TRUE
keyUsage               = critical,keyCertSign,cRLSign
subjectKeyIdentifier   = hash

[v3_leaf]
basicConstraints       = critical,CA:FALSE
keyUsage               = critical,digitalSignature
extendedKeyUsage       = critical,codeSigning,1.3.6.1.4.1.311.61.1.1
subjectKeyIdentifier   = hash
authorityKeyIdentifier = keyid,issuer
EOF

echo "== root =="
openssl genrsa -out "$PKI/root.key" 4096 2>/dev/null
openssl req -new -key "$PKI/root.key" \
  -subj "/CN=Odin Bringup Root CA/O=odin-bringup/OU=WoA lab" -out "$PKI/root.csr"
openssl ca -batch -selfsign -config "$PKI/ca.cnf" -keyfile "$PKI/root.key" \
  -in "$PKI/root.csr" -out "$PKI/root.pem" -extensions v3_ca -notext \
  -startdate "$START" -enddate "$END"

echo "== leaf =="
openssl genrsa -out "$PKI/leaf.key" 3072 2>/dev/null
openssl req -new -key "$PKI/leaf.key" \
  -subj "/CN=Odin Bringup Code Signing/O=odin-bringup/OU=WoA lab" -out "$PKI/leaf.csr"
openssl ca -batch -config "$PKI/ca.cnf" \
  -in "$PKI/leaf.csr" -out "$PKI/leaf.pem" -extensions v3_leaf -notext \
  -startdate "$START" -enddate "$END"

openssl x509 -in "$PKI/root.pem" -outform DER -out "$PKI/root.cer"
openssl x509 -in "$PKI/leaf.pem" -outform DER -out "$PKI/leaf.cer"
cat "$PKI/leaf.pem" "$PKI/root.pem" > "$PKI/chain.pem"
openssl verify -CAfile "$PKI/root.pem" "$PKI/leaf.pem"

echo
for f in root leaf; do
  openssl x509 -in "$PKI/$f.pem" -noout -subject -issuer -dates -fingerprint -sha1
  echo
done

# ---------------------------------------------------------------------------
echo "== re-signing catalogs =="
CERTDIR=${CERTDIR:-qc8350-drivers}
SRC=win25-work/$CERTDIR
OUT=out/cats
mkdir -p out/cats-orig "$OUT"
n=0
while IFS= read -r f; do
  b=$(basename "$f")
  [ -f "out/cats-orig/$b" ] || cp "$f" "out/cats-orig/$b"
  rm -f "$OUT/$b"
  osslsigncode sign -certs "$PKI/chain.pem" -key "$PKI/leaf.key" -h sha256 \
    -n "odin bringup" -in "out/cats-orig/$b" -out "$OUT/$b" >/dev/null
  cp "$OUT/$b" "$f"
  n=$((n+1))
done < <(find "$SRC" -name '*.cat' | sort)
echo "re-signed $n catalogs in $SRC and $OUT"
