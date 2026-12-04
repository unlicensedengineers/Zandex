#!/bin/bash
# Make the Store's keys (plans/store.md): a CA, the server's certificate for
# an address, and the Ed25519 key that signs the catalog.
#
#   make-keys.sh KEYDIR ADDRESS [ADDRESS...]     ADDRESS: an IP or a host name
#
# The private keys stay in KEYDIR (on the server; never in the repository).
# The two public files the system ships are KEYDIR/public/store-ca.pem and
# store-key.pem: copy them to assets/store/. An existing CA or signing key is
# kept (clients trust them); the server certificate is made again.
set -euo pipefail
[ $# -ge 2 ] || { echo "usage: $0 KEYDIR ADDRESS [ADDRESS...]" >&2; exit 2; }
dir=$1; shift
mkdir -p "$dir/public"; chmod 700 "$dir"
cd "$dir"

if [ ! -f ca.key ]; then
  openssl ecparam -name prime256v1 -genkey -noout -out ca.key
  openssl req -x509 -new -key ca.key -sha256 -days 7300 -subj "/CN=InstantOS Store CA" \
    -addext "basicConstraints=critical,CA:TRUE,pathlen:0" -addext "keyUsage=critical,keyCertSign,cRLSign" -out ca.pem
fi
if [ ! -f signing.key ]; then
  openssl genpkey -algorithm ed25519 -out signing.key
fi
openssl pkey -in signing.key -pubout -out public/store-key.pem
cp ca.pem public/store-ca.pem

san=""
for address in "$@"; do
  if [[ $address =~ ^[0-9.]+$ || $address == *:* ]]; then san+="IP:$address,"; else san+="DNS:$address,"; fi
done
openssl ecparam -name prime256v1 -genkey -noout -out server.key
openssl req -new -key server.key -subj "/CN=InstantOS Store" -out server.csr
printf 'subjectAltName=%s\nbasicConstraints=CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\n' "${san%,}" > server.ext
openssl x509 -req -in server.csr -CA ca.pem -CAkey ca.key -CAcreateserial -sha256 -days 825 -extfile server.ext -out server.pem 2>/dev/null
rm -f server.csr server.ext
chmod 600 ./*.key
echo "keys in $dir; ship $dir/public/store-ca.pem and store-key.pem"
