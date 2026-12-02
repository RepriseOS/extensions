# iAP Auth Bypass

Based on the RepriseOS core's [iAP auth bypass](https://github.com/RepriseOS/repriseos/blob/b9b1c62/payload/iap_auth.c), by RaduTek.

Lets accessories use authentication-gated iPod Accessory Protocol (iAP) lingos and commands without an Apple authentication coprocessor. Accessories answer the certificate and signature requests of the handshake as usual. The iPod accepts any answer.

Turning the extension off applies to the next handshake. Accessories already connected stay connected.

The handshake is described in the [iAP reversing notes](https://github.com/RepriseOS/repriseos/blob/b9b1c62/docs/iap-auth.md).

| | |
|---|---|
| Default | off |
| Memory | image only |
| Settings | none |
