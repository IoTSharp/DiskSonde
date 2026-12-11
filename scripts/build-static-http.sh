#!/bin/sh
set -eu
if [ "$#" -ne 3 ]; then
    echo "Usage: $0 ARCH SOURCE_ARCHIVE_DIR WORK_DIR" >&2
    exit 64
fi
arch=$1
archives=$(cd "$2" && pwd)
mkdir -p "$3"
work=$(cd "$3" && pwd)
prefix="$work/prefix"
curl=curl-8.24.0
openssl=openssl-3.5.10

cd "$archives"
sha256sum -c <<'HASHES'
879678355aba249bff88332d297dae28c606dbd435720faa52d166c2abf15ef4  curl-8.24.0.tar.gz
809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03  openssl-3.5.10.tar.gz
HASHES

case "$arch" in
    linux-armv7)
        target=linux-armv4
        export CC="${CC:?ARM toolchain CC is required}"
        unset CROSS_COMPILE PKG_CONFIG_SYSROOT_DIR
        export PKG_CONFIG=/usr/bin/pkg-config
        export AR="$("$CC" -print-prog-name=ar)" RANLIB="$("$CC" -print-prog-name=ranlib)"
        export CFLAGS='-O2 -march=armv7-a -mfloat-abi=soft'
        export LIBS='-latomic -pthread -lrt'
        set -- --host="$("$CC" -dumpmachine)" ;;
    linux-i386) target=linux-x86; export CC=gcc CFLAGS='-O2'; set -- ;;
    linux-x86_64) target=linux-x86_64; export CC=gcc CFLAGS='-O2'; set -- ;;
    *) exit 64 ;;
esac

cd "$work"
tar xf "$archives/$openssl.tar.gz"
tar xf "$archives/$curl.tar.gz"
cd "$openssl"
if [ "$arch" = linux-armv7 ]; then
    # PCCT's headers advertise functions absent from its static libc.
    # Use OpenSSL's own UID/GID checks and privilege-checked getenv fallback.
    sed -i 's/^#if __GLIBC_PREREQ(2, 17)$/#if 0/' crypto/getenv.c
    sed -i 's/^#if __GLIBC_PREREQ(2, 16)$/#if 0/' crypto/uid.c
fi
perl Configure "$target" --prefix="$prefix" --libdir=lib no-shared no-module no-dso no-tests \
    no-legacy no-ssl3 no-comp no-asm no-apps no-dgram
make -j2 build_libs
make install_dev

cd "$work/$curl"
PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig" LDFLAGS="-L$prefix/lib" CPPFLAGS="-I$prefix/include" \
    ./configure "$@" --prefix="$prefix" --enable-static --disable-shared --with-openssl="$prefix" \
    --enable-http --disable-proxy --disable-ldap --disable-ldaps --disable-rtsp --disable-dict \
    --disable-telnet --disable-tftp --disable-pop3 --disable-imap --disable-smtp --disable-smb \
    --disable-gopher --disable-mqtt --disable-ftp --disable-file --disable-ipfs --disable-websockets \
    --disable-aws --disable-ntlm --disable-negotiate-auth --disable-kerberos-auth --disable-netrc \
    --without-zlib --without-brotli --without-zstd --without-libpsl --without-libidn2 \
    --without-nghttp2 --without-librtmp --without-libssh2 --without-libssh \
    --without-ca-bundle --without-ca-path --disable-manual --disable-docs
make -j2 -C lib
make -C lib install
make -C include install
