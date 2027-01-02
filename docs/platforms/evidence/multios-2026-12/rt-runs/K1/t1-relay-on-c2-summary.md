### GMTP interop: relay on, 2 client(s), netem clean, IP protocol 100

Guest kernel `7.3.0-rc5`, demo exit 1.

| Node | GMTP datagrams | Bytes | Identical to sent | Decode errors | OK |
| --- | ---: | ---: | :---: | ---: | :---: |
| server (sent) | 33 | 43428 | | | |
| c1 | 12 | 15792 | no | 19 | no |
| c2 | 12 | 15792 | no | 19 | no |

- `segA-server.pcap`: 54 packets on IP protocol 100 (ACK 3, CLOSE 3, DATA 33, REGISTER 5, REGISTER_REPLY 1, REQUESTNOTIFY 1, RESET 7, ROUTE_NOTIFY 1)
- `segB-router.pcap`: 48 packets on IP protocol 100 (ACK 4, CLOSE 3, DATA 13, ELECT_REQUEST 1, ELECT_RESPONSE 1, FEEDBACK 2, REGISTER 4, REQUEST 8, REQUESTNOTIFY 10, RESET 2)
