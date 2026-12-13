# Security

Please report vulnerabilities privately through GitHub's "Report a vulnerability" button on the
Security tab, not in a public issue. Include the version (`pixelward --version` on Linux, the tray
tooltip on Windows) and steps to reproduce.

Of most interest: anything in the update path (version and checksum handling, the file replacement),
and any way a settings file or image could run code.

Release files carry build provenance. Verify one with
`gh attestation verify <file> --repo AlMujaini07/pixelward`.
