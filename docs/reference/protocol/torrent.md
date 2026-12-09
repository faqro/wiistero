# Torrent strategy

Source: `@trystero-p2p/torrent` 0.27.0 (WebTorrent tracker announces; Trystero's `createStrategy` with an offer pool).
Implementation: `src/signaling/torrent/torrent.cpp`, pool logic in `src/core/room_core_signal.cpp`. Enable with
`SignalingStrategy::Torrent` (`<wiistero/transports/torrent.hpp>`).

Torrent works differently from the topic strategies: there is no pub/sub topic, the **tracker is the matchmaker**. Peers announce
*pre-generated SDP offers*, and the tracker hands them to other peers announcing the same `info_hash`.

* **Relays.** `RelayConfig::urls` are `ws://`/`wss://` WebTorrent trackers; the defaults are in `defaultTorrentTrackers()`
  (`open.ftorrent.com`, `tracker.webtorrent.dev`, `tracker.openwebtorrent.com`, `tracker.btorrent.xyz`, `tracker.files.fm:7073/announce`).
  `redundancy` picks that many, like Trystero.
* **Info hash.** The first 20 characters of the hashed room topic (the same hash all strategies use, see [room-topics.md](room-topics.md)).
* **Announce.** JSON over the WebSocket: `{action:"announce", info_hash, peer_id, numwant:3, uploaded:0, downloaded:0, left:1,
  event:"started"|undefined, offers:[{offer_id, offer:{type:"offer", sdp}}]}`, repeated at the tracker's `interval` (clamped to
  10–120 s; 10 s when absent). Wiistero offers **one** pre-generated offer per announce.
* **Offer pool.** Offers are generated ahead of time and kept for 120 s (Trystero's retention). Offers are non-trickle: **trickle ICE is
  forced off** for this strategy. When a tracker relays an answer for a pooled `offer_id` the matching peer connection is claimed from the
  pool; unclaimed offers expire. An incoming offer from the tracker is answered (`{action:"announce", to_peer_id, offer_id, answer}`).
* **Signals** are not encrypted by the tracker protocol itself; Wiistero wraps the SDP exactly like Trystero (AES-GCM keyed from the room
  topic, answer AAD `answer|<answerer peerId>|<offerId>`), so the SDP is opaque to the tracker.
* Presence is implicit in the tracker's peer list; there is no re-announce on disconnect (`reannounceOnDisconnect() == false`).

Cost: this is the heaviest strategy, since an offer is prepared ahead of time. It is bounded to one pooled offer per announce and
120 s of retention.

Verified by `tests/interop/run-interop.mjs --strategy torrent --both-directions` against unmodified `@trystero-p2p/torrent` 0.27.0 peers
and the real `bittorrent-tracker` server package (WebSocket only), non-trickle and password rooms. Public trackers were not contacted by
the automated tests.
