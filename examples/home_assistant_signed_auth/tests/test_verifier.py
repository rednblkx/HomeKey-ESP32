"""Run: python -m unittest discover -s tests -v (from the example directory)."""
import importlib.util
import json
from pathlib import Path
import unittest

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

# Import the transport-independent code without requiring Home Assistant.
path = Path(__file__).resolve().parents[1] / "custom_components/homekey_signed_auth/verifier.py"
spec = importlib.util.spec_from_file_location("verifier", path)
v = importlib.util.module_from_spec(spec)
spec.loader.exec_module(v)

READER, ISSUER, ENDPOINT = "11" * 8, "22" * 8, "33" * 6


class Tests(unittest.TestCase):
    def setUp(self):
        self.now = 100.0
        self.key = Ed25519PrivateKey.generate()
        self.public = self.key.public_key().public_bytes_raw().hex()
        self.verifier = v.Verifier(self.public, READER, [(ISSUER, ENDPOINT)],
                                   lambda: self.now)

    def signed(self, **changes):
        data = dict(challenge=self.verifier.current_challenge(), readerId=READER,
                    issuerId=ISSUER, endpointId=ENDPOINT)
        data.update(changes)
        data["signature"] = self.key.sign(v.canonical_message(
            data["challenge"], data["readerId"], data["issuerId"], data["endpointId"])).hex()
        return data

    def test_success_and_replay(self):
        data = self.signed()
        self.assertEqual(self.verifier.accept(json.dumps(data))["reader_id"], READER)
        self.assertIsNone(self.verifier.accept(json.dumps(data)))
        self.verifier.current_challenge()
        self.assertIsNone(self.verifier.accept(json.dumps(data)))

    def test_expired(self):
        data = self.signed()
        self.now += v.TTL
        self.assertIsNone(self.verifier.accept(json.dumps(data)))

    def test_restart(self):
        data = self.signed()
        other = v.Verifier(self.public, READER, [(ISSUER, ENDPOINT)])
        other.current_challenge()
        self.assertIsNone(other.accept(json.dumps(data)))

    def test_retained(self):
        data = self.signed()
        self.assertIsNone(self.verifier.accept(json.dumps(data), retained=True))
        self.assertIsNotNone(self.verifier.accept(json.dumps(data)))

    def test_tampering(self):
        data = self.signed()
        data["signature"] = "00" * 64
        self.assertIsNone(self.verifier.accept(json.dumps(data)))

    def test_wrong_key(self):
        data = self.signed()
        other = Ed25519PrivateKey.generate()
        data["signature"] = other.sign(v.canonical_message(
            data["challenge"], READER, ISSUER, ENDPOINT)).hex()
        self.assertIsNone(self.verifier.accept(json.dumps(data)))

    def test_wrong_reader_and_device(self):
        for changes in ({"readerId": "aa" * 8}, {"issuerId": "bb" * 8},
                        {"endpointId": "cc" * 6}):
            self.assertIsNone(self.verifier.accept(json.dumps(self.signed(**changes))))

    def test_malformed(self):
        data = self.signed()
        for payload in ("{}", "[]", "null", "not json", "x" * 1025,
                        json.dumps(data | {"homekey": True}),
                        json.dumps(data | {"challenge": data["challenge"].upper()}),
                        json.dumps(data)[:-1] + ',"readerId":"11"}'):
            self.assertIsNone(self.verifier.accept(payload))

    def test_hex_validation(self):
        self.assertTrue(v.is_hex("0123456789abcdef", 16))
        for value in (None, 1234, b"abcd", "ABCD", "abc", "abcde",
                      "ab\nc", "ab c", "abｃｄ", "abg0"):
            with self.subTest(value=value):
                self.assertFalse(v.is_hex(value, 4))

    def test_repeated_challenge(self):
        first = self.verifier.current_challenge()
        self.now += 2
        self.assertEqual(first, self.verifier.current_challenge())
        self.now += v.TTL
        self.assertNotEqual(first, self.verifier.current_challenge())


if __name__ == "__main__":
    unittest.main()
