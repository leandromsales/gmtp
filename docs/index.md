# GMTP documentation

The Global Media Transmission Protocol (GMTP) is a transport protocol for live media distribution, with relays (GMTP-Inter) and two congestion-control mechanisms (GMTP-MCC and GMTP-UCC). It is developed at [github.com/leandromsales/gmtp](https://github.com/leandromsales/gmtp).

This site is built from the `docs/` folder of that repository.

## Start here

1. [Platform support matrix](platforms/README.md): which operating systems GMTP runs on, through which strategy, and how mature each port is.
2. [Platform document template](platforms/TEMPLATE.md): the structure every per-platform guide follows.
3. [Adding a platform](platforms/CONTRIBUTING.md): what goes into the shared core and what goes into OS-specific folders, and the checklist for a new port.

## Program

The multi-OS program is tracked in the epic [#58](https://github.com/leandromsales/gmtp/issues/58). Architecture decisions will be published under `docs/architecture/` and `docs/decisions/` as they are merged.
