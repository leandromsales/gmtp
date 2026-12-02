# gmtp-relayd

Portable user-space GMTP relay and IP-protocol-100 / GMTP-over-UDP gateway
(issue #65, ADR-0001). See `docs/platforms/relayd.md`.

```sh
cmake -S tests -B out/tests
cmake --build out/tests
./out/tests/gmtp-relayd -c relayd/conf/relayd.conf.sample
```
