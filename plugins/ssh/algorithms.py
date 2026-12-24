"""What is offered to a server: modern first, and then what old gear needs.

From terminaltelemetry2's ssh/client.py (same author, GPLv3), which had it from
netlapse and Secure Cartography.

PARAMIKO IS PINNED TO 4.0.0, and cryptography below 52. paramiko 5 drops
the SHA-1 signatures, and 3DES comes from cryptography, which may drop it in
any release. tests/python/test_ssh_plugin.py connects to servers that speak
nothing else, so a change of either pin that loses one is seen.
paramiko 4 has no DSA: a device with only an ssh-dss host key can't be reached.
"""
import paramiko

KEX = (
    "curve25519-sha256@libssh.org",
    "ecdh-sha2-nistp256", "ecdh-sha2-nistp384", "ecdh-sha2-nistp521",
    "diffie-hellman-group16-sha512",
    "diffie-hellman-group-exchange-sha256",
    "diffie-hellman-group14-sha256",
    "diffie-hellman-group14-sha1",
    "diffie-hellman-group-exchange-sha1",
    "diffie-hellman-group1-sha1",
)
CIPHERS = (
    "aes128-ctr", "aes192-ctr", "aes256-ctr",
    "aes256-gcm@openssh.com", "aes128-gcm@openssh.com",
    "aes128-cbc", "aes256-cbc", "aes192-cbc", "3des-cbc",
)
HOST_KEYS = (
    "ssh-ed25519",
    "ecdsa-sha2-nistp256", "ecdsa-sha2-nistp384", "ecdsa-sha2-nistp521",
    "rsa-sha2-512", "rsa-sha2-256", "ssh-rsa",
)
RSA_SHA2 = ("rsa-sha2-512", "rsa-sha2-256")

_WEAK = ("-cbc", "group1-sha1", "group14-sha1", "group-exchange-sha1", "hmac-md5", "hmac-sha1",
         "ssh-rsa")


class Transport(paramiko.Transport):
    """paramiko's, which forgets the key exchange once it is over: remembered
    here so that the user can be told of an old one."""
    kex = ""

    @property
    def kex_engine(self):
        return self._engine

    @kex_engine.setter
    def kex_engine(self, engine):
        self._engine = engine
        for name, kind in self._kex_info.items():
            if type(engine) is kind:
                self.kex = name


def missing():
    """What is in the lists above and this paramiko can't do."""
    t = paramiko.Transport
    return ([k for k in KEX if k not in t._kex_info] +
            [c for c in CIPHERS if c not in t._cipher_info] +
            [k for k in HOST_KEYS if k not in t._key_info])


def offer(transport, known_types=()):
    """Sets what `transport` offers. The types of host key already known for
    the server go first, as OpenSSH does it: a server with several keys would
    otherwise show another one than last time, and look like a new host."""
    options = transport.get_security_options()
    have = paramiko.Transport
    options.kex = tuple(k for k in KEX if k in have._kex_info)
    options.ciphers = tuple(c for c in CIPHERS if c in have._cipher_info)
    known = {a for t in known_types for a in (RSA_SHA2 + ("ssh-rsa",) if t == "ssh-rsa" else (t,))}
    keys = [k for k in HOST_KEYS if k in have._key_info]
    options.key_types = tuple(sorted(keys, key=lambda k: k not in known))  # stable


def weak(transport):
    """The names of what was agreed that is no longer considered safe."""
    used = [transport.kex, transport.local_cipher, transport.local_mac, transport.host_key_type]
    return [u for u in used if u and any(w in u for w in _WEAK)]
