# SPDX-License-Identifier: GPL-3.0-or-later
"""Mail headers from git format-patch files."""

from collections.abc import Iterable
from email.policy import default


def patch_subject(lines: Iterable[str]) -> str:
    """Return the unfolded, RFC 2047-decoded Subject, including its patch prefix."""
    headers = iter(lines)
    for line in headers:
        if not line:
            break
        name, colon, value = line.partition(":")
        if not colon or name.lower() != "subject":
            continue
        parts = [value]
        for continuation in headers:
            if not continuation.startswith((" ", "\t")):
                break
            parts.append(continuation.strip())
        subject = " ".join(parts).strip()
        # Decode after unfolding so whitespace between adjacent encoded words is dropped by the mail parser.
        return str(default.header_factory("Subject", subject)) if "=?" in subject else subject
    return ""
