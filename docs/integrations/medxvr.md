# MedXVR integration

MedXVR is a Unity medical-simulation project that uses GMTP to distribute session state to many participants, with the Photon Unity Networking build already in that repository as the fallback path. The integration document and the notes for a later multiplayer stack are kept in the MedXVR repository, not here:

1. [leandromsales/medxvr-unity: docs/GMTP-INTEGRATION.md](https://github.com/leandromsales/medxvr-unity/blob/main/docs/GMTP-INTEGRATION.md) describes how the simulator sends session state over GMTP, how that path sits beside PUN 2.40, and the answers to the integration questions.
2. [leandromsales/medxvr-unity: docs/FUTURE-MULTIPLAYER-NOTES.md](https://github.com/leandromsales/medxvr-unity/blob/main/docs/FUTURE-MULTIPLAYER-NOTES.md) records the later move to a current multiplayer stack. It is not part of the GMTP reconstruction.

A related research note, written for MedXVR, studies which GMTP behaviours already exist as socket options and which could become negotiable per socket (`setsockopt`, carried in the connection request and stored per socket). It is archived here as [docs/research/medxvr-gmtp-transport-feasibility.md](../research/medxvr-gmtp-transport-feasibility.md) and is input to issue [#186](https://github.com/leandromsales/gmtp/issues/186).
