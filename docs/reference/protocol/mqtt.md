# MQTT strategy

Source: `@trystero-p2p/mqtt` `index.mjs` (uses mqtt.js `connect(url, {queueQoSZero:false, resubscribe:false})`).
Implementation: `src/signaling/mqtt/mqtt.cpp`.

* **Brokers.** `wss://broker.emqx.io:8084/mqtt`, `wss://public:public@public.cloud.shiftr.io`,
  `wss://broker.hivemq.com:8884/mqtt`, `wss://test.mosquitto.org:8081/mqtt`; all four used by default
  (`redundancy` 4, *no* shuffling).
* **Transport.** WebSocket with subprotocol `mqtt`, binary frames carrying a raw MQTT 3.1.1 byte stream.
  URL credentials (`user:pass@`) become the CONNECT username/password.
* **CONNECT.** protocol `MQTT` level 4, clean session, keepalive 60 s, client ID `mqttjs_<8 hex>`.
* **Topics.** The same hashed topics as every strategy ([room-topics.md](room-topics.md)); payload is the raw
  JSON string, QoS 0, no retain.
* **Subscribe.** One SUBSCRIBE (QoS 0) for `[selfTopic, rootTopic]`; the room announces after SUBACK.
  Announcements are re-published after a re-subscribe following a reconnect.
* **Keepalive.** PINGREQ every 30 s of silence; the connection is dropped (and re-established) after 90 s without
  traffic.

Tested against the four real public brokers with certificate verification on (`run-interop.mjs --public`).
