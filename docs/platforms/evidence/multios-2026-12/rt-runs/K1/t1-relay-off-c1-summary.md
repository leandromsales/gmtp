### GMTP interop: relay off, 1 client(s), netem clean, IP protocol 100

Guest kernel `7.3.0-rc5`, demo exit 0.

| Node | GMTP datagrams | Bytes | Identical to sent | Decode errors | OK |
| --- | ---: | ---: | :---: | ---: | :---: |
| server (sent) | 983 | 1292500 | | | |
| c1 | 983 | 1292500 | yes | 0 | yes |

- `segA-server.pcap`: 1762 packets on IP protocol 100 (ACK 771, CLOSE 2, DATA 983, REGISTER 2, REGISTER_REPLY 1, RESET 2, ROUTE_NOTIFY 1)
- `segB-router.pcap`: 1770 packets on IP protocol 100 (ACK 771, CLOSE 2, DATA 983, REGISTER 2, REGISTER_REPLY 1, REQUEST 8, RESET 2, ROUTE_NOTIFY 1)
