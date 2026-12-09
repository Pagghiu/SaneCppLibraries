# Schannel TLS 1.3 KeyUpdate interoperability

This diagnostic runs the public SC Schannel TLS 1.3 connection in both roles against OpenSSL 3. Each role negotiates `TLS_AES_128_GCM_SHA256` and `TLS_AES_256_GCM_SHA384` in separate connections. The OpenSSL peer confirms a baseline echo, sends five KeyUpdates across one connection, and requires an authenticated reciprocal KeyUpdate before the echo for each of the three requested updates. The other two updates request no reply. Schannel receives ciphertext in chunks of at most 17 bytes and drains output through a 37-byte buffer. Both peers verify the exchange of `close_notify`. [RFC 9846 §4.7.3](https://www.rfc-editor.org/rfc/rfc9846.html#section-4.7.3)

The OpenSSL server issues two session tickets and presents a certificate with a 10,000-byte comment to exercise handshake reassembly within the 16 KiB message limit. The Schannel client discards the tickets.

The Windows side uses a temporary caller-owned test signing key and self-signed leaf from the existing fixture. OpenSSL verifies the leaf against the copy sent over the fixture channel and checks the name `localhost`. The Schannel client uses `InsecureNoVerify` for the isolated OpenSSL fixture. The test makes no system trust changes and loads OpenSSL only in the independent test peer. The Windows workflow runs the four combinations on native x64 using the runner image’s OpenSSL 3 installation.

## Run with a separate peer host

1. On a macOS or Linux host with Python 3 and the OpenSSL 3 development files, build and start the independent peer.

   ```sh
   c++ -std=c++17 -Wall -Wextra -Werror $(pkg-config --cflags openssl) \
       Support/Scripts/TlsKeyUpdate/OpenSslPeer.cpp -o /tmp/sc-key-update-peer \
       $(pkg-config --libs openssl)
   python3 Support/Scripts/TlsKeyUpdate/Listen.py /tmp/sc-key-update-peer --openssl openssl
   ```

2. Forward guest loopback port 24989 to host loopback port 24989. Use the SSH destination for your Windows guest in place of `windows-guest` and keep the session running until the test finishes.

   ```sh
   ssh -NT -o ExitOnForwardFailure=yes -R 127.0.0.1:24989:127.0.0.1:24989 windows-guest
   ```

3. In an MSVC developer environment for the intended Windows architecture, build the pump with a Windows SDK that exposes the Schannel message-mode API. Run the fixture from a signed-in Windows desktop session with Windows PowerShell 5.1 or PowerShell 7 so the CurrentUser signing key is usable.

   ```powershell
   cl /nologo /std:c++17 /permissive- /W4 /WX /EHsc /Fe:SchannelPump.exe `
       Support\Scripts\TlsKeyUpdate\SchannelPump.cpp Libraries\Tls\Tls.cpp crypt32.lib ncrypt.lib ws2_32.lib
   powershell.exe -File Support\Scripts\TlsKeyUpdate\RunSchannel.ps1 -Pump .\SchannelPump.exe
   ```

   Set `--port` on the host and `-Port` on Windows if you need different loopback ports. Match the forwarding endpoints to those ports.

4. Require four `PASS` lines and a zero exit status on each side. The Windows runner also verifies that the borrowed fixture key was deleted.

## Run both processes locally on Windows

Build the pump as shown above, then compile the independent peer against the x64 OpenSSL 3 development files. Put the matching OpenSSL DLLs and command-line executable on the test process PATH. Run the following in PowerShell 7 from the repository root. Python binds an available loopback port and starts the pump fixture after the listener is ready.

```powershell
python Support/Scripts/TlsKeyUpdate/Listen.py .\OpenSslPeer.exe --openssl openssl.exe --port 0 --pump .\SchannelPump.exe
```
