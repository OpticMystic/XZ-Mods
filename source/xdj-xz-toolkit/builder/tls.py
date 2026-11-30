# SPDX-License-Identifier: MIT
"""HTTPS for the backend's downloads, always verified.

A download is accepted when either verifier trusts the server:

1. the operating system's own verifier (truststore: Windows CertGetCertificateChain, macOS Security). It sees every
   root in the Windows store, including roots a company or security product installed, and it fetches the public
   roots Windows adds on demand. Python's own view of the Windows store only lists roots already present, and
   browsers no longer fill that store, so a fresh PC can lack the root a download host chains to (GitHub #7);
2. OpenSSL with the Windows store as Python reads it plus the Mozilla roots bundled with the app (certifi).

Certificate verification is never turned off.
"""
from __future__ import annotations
import ssl
import urllib.error
import urllib.request


class CertificateError(urllib.error.URLError):
    """No verifier trusted the server's certificate."""


def _system_context():
    try:
        import truststore
    except ImportError:
        return None
    return truststore.SSLContext(ssl.PROTOCOL_TLS_CLIENT)


def _bundled_context():
    context = ssl.create_default_context()
    try:
        import certifi
    except ImportError:
        return context
    context.load_verify_locations(cafile=certifi.where())
    return context


def contexts():
    return [context for context in (_system_context(), _bundled_context()) if context is not None]


def _certificate_failure(exc):
    reason = getattr(exc, 'reason', exc)
    return isinstance(reason, ssl.SSLCertVerificationError)


def urlopen(request, timeout):
    failures = []
    for context in contexts():
        try:
            return urllib.request.urlopen(request, timeout=timeout, context=context)
        except (urllib.error.URLError, ssl.SSLError) as exc:
            if isinstance(exc, urllib.error.HTTPError) or not _certificate_failure(exc):
                raise
            failures.append(getattr(exc, 'reason', exc))
    raise CertificateError(failures[-1])
