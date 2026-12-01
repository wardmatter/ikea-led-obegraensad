Source: https://github.com/Sendspin/sendspin-cpp
Commit: f49a5bf29fb909e134b68bc63c3405ae20d52b23
Only core, ESP transports and the visualizer role are compiled. Player/source/codecs/artwork/metadata/controller/color are disabled.

Local compatibility patch: `src/esp/ws_server.cpp` checks completed WebSocket upgrades on the HTTP server task when the prebuilt Arduino SDK omits CONFIG_HTTPD_WS_POST_HANDSHAKE_CB_SUPPORT. IDF 5.5.5 otherwise skips the upgrade GET callback, leaving valid connections pending until timeout. Delivery remains idempotent; raw TCP sessions still time out. An arriving first frame also delivers the completed upgrade before processing data.

Local memory tuning: the lamp sets SENDSPIN_RESIDENT_JSON_BYTES to 2048 to size the resident inbound ring. Larger messages retain the upstream on-demand fallback path, and the pre-admission message limit is unchanged. This frees contiguous heap for the weather HTTPS client while Sendspin remains online.
