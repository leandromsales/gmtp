### GMTP interop: relay off, 1 client(s), netem clean, IP protocol 100

Guest kernel `7.3.0-rc5`, demo exit 0.

| Node | GMTP datagrams | Bytes | Identical to sent | Decode errors | OK |
| --- | ---: | ---: | :---: | ---: | :---: |
| server (sent) | 981 | 1290996 | | | |
| c1 | 981 | 1290996 | yes | 0 | yes |

- `segA-server.pcap`: 1776 packets on IP protocol 100 (ACK 787, CLOSE 2, DATA 981, REGISTER 2, REGISTER_REPLY 1, RESET 2, ROUTE_NOTIFY 1)
- `segB-router.pcap`: 1784 packets on IP protocol 100 (ACK 787, CLOSE 2, DATA 981, REGISTER 2, REGISTER_REPLY 1, REQUEST 8, RESET 2, ROUTE_NOTIFY 1)
