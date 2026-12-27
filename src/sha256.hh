/* SPDX-License-Identifier: Apache-2.0
   sha256.hh -- the SHA-256 digest, written out from its standard.

   Purpose.  To recompute the digest of every message in an export, without
   borrowing a library whose correctness the auditor must then take on trust.
   Design.   One pure function over a complete buffer; no streaming state.
   Sources.  NIST FIPS 180-4, sections 4.1.2, 4.2.2, 5.1.1, 5.3.3 and 6.2.  */

#ifndef ROADRUNNER_SHA256_HH
#define ROADRUNNER_SHA256_HH

#include <array>
#include <cstddef>
#include <cstdint>

namespace roadrunner
{
using Digest = std::array<std::uint8_t, 32>;

/* Return the SHA-256 digest of the LENGTH bytes at DATA.  */
Digest sha256 (const std::uint8_t *data, std::size_t length);
}

#endif
