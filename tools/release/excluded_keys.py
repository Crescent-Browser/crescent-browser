"""The public keys that must never be pinned or trusted: every key whose private half is published or derivable.

These are the Ed25519 public keys of the conformance vectors (tests/fixtures/update-manifest-vectors.json and
tests/fixtures/filter-list-manifest-vectors.json), whose seeds or test keys anyone can read, and the RFC 8032 test key. A
pinned key list that held one would let anybody sign an update or a filter-list manifest the apps would accept.

They are written here, with the loaders, and not read from the fixtures at run time: a checkout without the fixtures (or with
them changed) must not turn the check into an empty one. tests/release_keys_test.py holds this list equal to the keys the
fixtures contain, so a new vector key cannot be forgotten. Public keys only; nothing here can sign.
"""
import base64

_PUBLIC_KEYS = (
    'PUAXw+hDiVqStwqnTRt+vJyYLM8uxJaMwM1V8Sr0Zgw=',  # RFC 8032 test 2
    'SSxupvReG8QsywerXdWgirQcg8iPpe9yrxvqMl9Gu9I=',  # update vectors: conformance-test-1 (keys[0])
    'nbMYesM5P/gHW/MTXTmbkspO56giRkTL1kBXnaySCuw=',  # update vectors: conformance-test-2 (keys[1])
    'sAHR1Kd50+fWFx0z0089YknJT5w2RXqej/sss3xtjzw=',  # update vectors: conformance-test-3 (a published seed)
    'uzpn4xrasjdlp3ptkBgPHt/mAhNIDkZ+njr52y3h0pM=',  # filter-list vectors: test-only-lists-0
    'WK+YmiSoE3wkOYb3HkwOypTuqRxm3vHFsBjz3qw0TgU=',  # filter-list vectors: test-only-lists-1
    't2R3ESM70rckWwiDMtcmdti0QdG9A020+iHe/QaSHgs=',  # filter-list vectors: test-only-lists-2
)

EXCLUDED_TEST_KEYS = frozenset(base64.b64decode(key, validate=True) for key in _PUBLIC_KEYS)
assert len(EXCLUDED_TEST_KEYS) == len(_PUBLIC_KEYS) and all(len(key) == 32 for key in EXCLUDED_TEST_KEYS)
