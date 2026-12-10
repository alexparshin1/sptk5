# Next synchronized SPTK / XMQ release

## A schema element may not name a type and restrict it inline

- `wsdl2cxx` read an element's `type` attribute first and, when it was there, never looked at the inline `xsd:simpleType`: the restriction - a pattern, an enumeration - was dropped without a word, and the generated class accepted values the schema says it rejects. XSD forbids the pair, so the parser now refuses it and names the element; before, the schema could say one thing and the generated validation another.
- A restriction on an optional element is checked only when the element carries a value. The check used to run on the absent field as an empty string, so a restriction that finally took effect rejected every document that left the field out. XMQ's `bind_ip` was written around this: its pattern spells the empty alternative `^(|\d+\.\d+\.\d+\.\d+)$` because the check ran when the field was absent.
- Found in XMQ's `xmq.wsdl`: nine elements declared both, the listener's `proxy_protocol` enumeration (`none|v1|v2`) among them. Once the enumeration was live, a configuration without that field was refused with "The value '' is invalid for restriction on element Listener.proxy_protocol".
- Tests: an element carrying both is refused and the message names the element; an optional inline enumeration generates the null-guarded check, and its absent value is not rejected.

## Bulk inserts read the rows a RETURNING statement produces

- `BulkQuery` appends `RETURNING` whenever it is given the auto-increment column name, and only read that result set when the caller asked for the ids. Without ids it ran the statement through `exec()`, which stops at the first row: PostgreSQL executes these statements in single-row mode, so the rest of the rows and the command completion stayed pending on the connection, and every later insert on that connection inserted nothing while raising nothing. SQLite surfaced the same state as a failed commit - "cannot commit transaction - SQL statements in progress" - and lost the same batches.
- The rows are now always read to the end, and collected only when the caller asked for them.
- Found by XMQ's persistence measurement tool, which reported batches as written while the table grew by one and then stopped.
- Test: four batches of three rows through one `BulkQuery` that names the key column and does not request the ids, twelve rows expected. On SQLite it fails with a locked table before the change and passes after; the SQLite suite runs 10 of 10.

## PROXY protocol support for TCP servers

- Add `ProxyProtocol` and `ProxyHeader`: parse and read the PROXY protocol v1 and v2 headers a proxy prepends to a connection, so a server behind one learns the client's real address, port and, for v2, the TLS common name and version. The header is untrusted input and is validated as such: truncated or oversized headers, an unknown command or family, a malformed or non-UTF-8 SSL field, and a header of a version the caller did not ask for are refused.
- Add `Socket::peek()`, a non-destructive read, so a protocol stacked in front of another can decide how much of the stream is its own without consuming the application's first bytes.
- `ProxyProtocol::read()` consumes exactly the header and leaves whatever the proxy pipelined after it in the stream; the wait for the header is bounded by one timeout for the whole header.
- `FastTCPServer::allowConnection()` now receives the accepted socket and a mutable peer address. A server that reads a PROXY header there replaces the address in place, so its allow list, log lines and connection objects all see the client. The earlier two-argument form is still called, so existing overrides keep deciding.
- Tests cover both wire formats, the length-field and TLV handling, a fragmented header, a header pipelined with application bytes, the timeout, and the address as an IPv4 allow list needs it.

## A WebSockets transport that a server can build on

- Rewrite the frame codec. `WSWebSocketsMessage::encode()` wrote no length marker for payloads of 126 bytes or more, and wrote the 64-bit length in host byte order, so a server could send only frames under 126 bytes; `decode()` read lengths and payloads through unaligned casts, and had no bound to check them against. Both now follow RFC 6455, take the bytes received as an explicit limit, and report "not complete yet" rather than assuming a whole frame arrived.
- Add `WSWebSocketStream`, a byte stream over frames: partial frames, several frames in one read, fragmentation with control frames interleaved, ping answered, close echoed once, text validated as UTF-8, and a configurable message limit. It touches no socket, so it is tested without a network and works over TCP or TLS.
- Add `ws::acceptKey()`, `ws::negotiateSubprotocol()` and `ws::writeUpgradeResponse()`, so a server with its own connection loop can answer the upgrade without owning an instance of the WSDL protocol class.
- `WSWebSocketsProtocol::process()` now runs on the stream and echoes what it receives, instead of replying "Hello" and "World" to every frame.

## SPTK 5.6.13: allocation-free `BufferStorage` move construction

- Replace the `malloc(1)` used to reset the source in `BufferStorage(BufferStorage&&)` with a null empty state. Move assignment already uses that state.
- Define and preserve the moved-from contract. Audit operations that must work on an empty buffer, including `reset(0)`, copy assignment from an empty buffer, and `c_str()`. Initialize storage lazily where a writable byte is required, without checks on every hot-path call or a public `isNull()` requirement.
- Test moving empty and nonempty buffers, then destroying, assigning to, resetting, and reading the moved-from source. Run the SPTK unit tests and verify the per-move allocation count.
- Coordinate delivery with the corresponding XMQ release. XMQ commit `9c4266c` avoids the two one-byte allocations locally for each received PUBLISH until SPTK has a general fix. The XMQ P2P latency comparison did not show a repeatable gain, so retain the allocation count as the measured benefit.
