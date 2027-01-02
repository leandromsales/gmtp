### GMTP interop: relay off, 1 client(s), netem clean, IP protocol 100

Guest kernel `7.3.0-rc5`, demo exit 0.

| Node | GMTP datagrams | Bytes | Identical to sent | Decode errors | OK |
| --- | ---: | ---: | :---: | ---: | :---: |
| server (sent) | 981 | 1290808 | | | |
| c1 | 981 | 1290808 | yes | 0 | yes |

- `segA-server.pcap`: 1948 packets on IP protocol 100 (ACK 961, CLOSE 2, DATA 981, REGISTER 1, REGISTER_REPLY 1, RESET 1, ROUTE_NOTIFY 1)
- `segB-router.pcap`: 1952 packets on IP protocol 100 (ACK 961, CLOSE 2, DATA 981, REGISTER 1, REGISTER_REPLY 1, REQUEST 4, RESET 1, ROUTE_NOTIFY 1)
