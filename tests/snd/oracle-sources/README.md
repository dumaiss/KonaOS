# Fixed sound-oracle inputs

These raw ZTR songs are the fixed inputs for the committed engine oracles.
`fixtures/gen_fixtures.py` reencodes them with the maintained local converter
and stamps the protected resident-section checksum. The resulting fixtures and
golden traces remain unchanged. Their source identities are retained in the
engineering evidence.

Current authoring sources live in `UserSoftware/SNTracker/songs`; they evolve
independently and are converted and played by the standalone SDK tests. Do not
replace fixed oracle input with a newer score merely to update an authoring
example. Oracle changes require an explained input/reference change.
