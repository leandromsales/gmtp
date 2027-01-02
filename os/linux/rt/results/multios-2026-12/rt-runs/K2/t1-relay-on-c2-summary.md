### GMTP interop: relay on, 2 client(s), netem clean, IP protocol 100

Guest kernel `7.3.0-rc5`, demo exit 1.

| Node | GMTP datagrams | Bytes | Identical to sent | Decode errors | OK |
| --- | ---: | ---: | :---: | ---: | :---: |
| server (sent) | 983 | 1292876 | | | |
| c1 | 704 | 925712 | no | 324 | no |
| c2 | 627 | 824380 | no | 358 | no |

- `segA-server.pcap`: 993 packets on IP protocol 100 (ACK 5, CLOSE 1, DATA 983, REGISTER 1, REGISTER_REPLY 1, RESET 1, ROUTE_NOTIFY 1)
- `segB-router.pcap`: 863 packets on IP protocol 100 (ACK 4, CLOSE 7, DATA 704, ELECT_REQUEST 1, ELECT_RESPONSE 1, FEEDBACK 141, REQUEST 2, REQUESTNOTIFY 3)
