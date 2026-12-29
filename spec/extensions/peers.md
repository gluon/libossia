<!--
SPDX-FileCopyrightText: 2026 CNRS
SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
SPDX-License-Identifier: MIT
-->

# `PEERS` and `CLIENT_NAME`

An optional extension to the [OSCQuery proposal](https://github.com/Vidvox/OSCQueryProposal). It is backward compatible: a client or a server that does not know it is unaffected.

## Purpose

Let any client see who is connected to a server and who follows what, so that a tool can draw the live map of a setup (who sends to whom, who listens to which address) without a central component. The proposal has no way to ask this.

## Declaration

A server that supports the extension declares both keys in the `EXTENSIONS` of its `HOST_INFO`:

```json
"EXTENSIONS": { "PEERS": true, "CLIENT_NAME": true }
```

A client must not send `CLIENT_NAME` nor query `?PEERS` to a server that does not declare them.

## `CLIENT_NAME`: client to server, WebSocket text frame

```json
{ "COMMAND": "CLIENT_NAME", "DATA": "<name>" }
```

`DATA` is a string chosen by the client, typically its own `HOST_INFO` `NAME` when it is also a server. The server keeps it for the lifetime of that WebSocket connection. A later `CLIENT_NAME` on the same connection replaces it.

## `?PEERS`: HTTP, at the root only

`GET /?PEERS` returns:

```json
{
  "CLIENTS": [
    { "IP": "192.0.2.20", "PORT": 53122, "NAME": "scene",
      "OSC_PORT": 9001, "SENDER_PORT": 9001,
      "LISTEN": ["/gain", "/pos"], "PACKETS": 1234 }
  ],
  "SENDERS": [
    { "IP": "192.0.2.31", "PORT": 50211, "PACKETS": 87, "LAST_MS": 120 }
  ]
}
```

- `CLIENTS`: one entry per open WebSocket connection.
  - `IP`, `PORT`: the remote end of the WebSocket connection.
  - `NAME`: what the client gave with `CLIENT_NAME`; absent if it gave none.
  - `OSC_PORT`, `SENDER_PORT`: `LOCAL_SERVER_PORT` and `LOCAL_SENDER_PORT` of the client's `START_OSC_STREAMING`; absent if it sent none.
  - `LISTEN`: the addresses the client listens to.
  - `PACKETS`: the number of values received from that client.
  - `CALLS_LOST`: the number of calls the server left out for that client since it connected, its queue being full (rule R20 of [rules.md](../rules.md)); absent if the server does not declare `LISTEN_CALLS`.
- `SENDERS`: the UDP sources that are not matched to a WebSocket client, most recent first, bounded by the server. `LAST_MS`: milliseconds since the last packet of that source.
- A field the server cannot fill is omitted, never `null`.

`?PEERS` is defined at the root only. This specification does not say what a server answers to `?PEERS` on another path.

## Former names

`?PRISM_CONNECTIONS` and `PRISM_NAME` were the first names of this extension. They are not part of this specification: a server that still answers them does so on its own account, and should then declare them in `EXTENSIONS` (rule R4 of [rules.md](../rules.md)).

## Frames

`frames/server/r08-*.json` and `frames/client/r08-*.json`, see [frames/README.md](../frames/README.md).

## Open points

- A change notification: a live map needs to know when the answer changes (a client connects, leaves, or changes what it listens to) without polling.
- A per-address variant, only if a mapping tool needs it.
- Privacy: the reply exposes the IP addresses of the other peers; a server may restrict it.
