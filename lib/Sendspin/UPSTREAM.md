Source: https://github.com/Sendspin/sendspin-cpp
Commit: 78b13d5edcd38b9c95295722884edb60d7a3284d
Only core, ESP transports and the visualizer role are compiled. Player/source/codecs/artwork/metadata/controller/color are disabled.

Local compatibility patch: `src/esp/ws_server.cpp` checks completed WebSocket upgrades on the HTTP server task when the prebuilt Arduino SDK omits CONFIG_HTTPD_WS_POST_HANDSHAKE_CB_SUPPORT. IDF 5.5.5 otherwise skips the upgrade GET callback, leaving valid connections pending until timeout. Delivery remains idempotent; raw TCP sessions still time out. An arriving first frame also delivers the completed upgrade before processing data.
