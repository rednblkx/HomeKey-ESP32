"""Transport-independent, single-reader HomeKey authorization verifier."""
import json
import secrets
import time

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey

DOMAIN = "HomeKey-ESP32 signed-auth v1"
FIELDS = {"challenge": 64, "readerId": 16, "issuerId": 16,
          "endpointId": 12, "signature": 128}
TTL = 15.0


def is_hex(value, length):
    return (isinstance(value, str) and len(value) == length
            and all(c in "0123456789abcdef" for c in value))


def canonical_message(challenge, reader, issuer, endpoint):
    return "\n".join((DOMAIN, challenge, reader, issuer, endpoint)).encode("ascii")


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("Duplicate JSON key")
        result[key] = value
    return result


class Verifier:
    """Only the currently outstanding random challenge can be consumed once."""

    def __init__(self, public_key, reader, authorized, clock=time.monotonic):
        if not is_hex(public_key, 64) or not is_hex(reader, 16):
            raise ValueError("Invalid public key or reader ID")
        if not authorized or not all(is_hex(i, 16) and is_hex(e, 12)
                                     for i, e in authorized):
            raise ValueError("Invalid or empty device allowlist")
        self.key = Ed25519PublicKey.from_public_bytes(bytes.fromhex(public_key))
        self.reader = reader
        self.authorized = frozenset(authorized)
        self.clock = clock
        self.challenge = None
        self.expires = 0

    def current_challenge(self):
        if self.challenge is None or self.clock() >= self.expires:
            self.challenge = secrets.token_hex(32)
            self.expires = self.clock() + TTL
        return self.challenge

    def accept(self, payload, retained=False):
        if retained or not isinstance(payload, (str, bytes)) or len(payload) > 1024:
            return None
        if self.challenge is None or self.clock() >= self.expires:
            return None
        try:
            obj = json.loads(payload, object_pairs_hook=unique_object)
            if not isinstance(obj, dict) or obj.keys() != FIELDS.keys():
                return None
            if not all(is_hex(obj[key], size) for key, size in FIELDS.items()):
                return None
            c, r, i, e = (obj[k] for k in ("challenge", "readerId", "issuerId", "endpointId"))
            if c != self.challenge or r != self.reader or (i, e) not in self.authorized:
                return None
            self.key.verify(bytes.fromhex(obj["signature"]), canonical_message(c, r, i, e))
        except (ValueError, UnicodeError, InvalidSignature, RecursionError):
            return None
        # Consume before returning to the caller: no await between check and use.
        if self.clock() >= self.expires:
            return None
        self.challenge = None
        return {"reader_id": r, "issuer_id": i, "endpoint_id": e}
