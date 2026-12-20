# HTTPS-0007: Bound server storage by protocol

Status: Accepted for Draft.

Keep HttpsServer<N> as the runtime-selectable listener. A second, optional
version argument restricts both version bounds and the provider floor before
any storage is activated. With TLS 1.3 fixed on macOS, only Network.framework
can be selected. An empty span replaces the unused per-peer socket array in
the union; no native record buffers or event queues are shortened.

Linux and Windows use the socket path for both versions. The same fixed
version declaration is portable, but only the macOS transport split saves
storage. Test both layouts with repeated start and stop, compare sizeof
for equal capacity and exercise two concurrent keep-alive peers.
