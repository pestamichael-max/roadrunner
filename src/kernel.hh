/* SPDX-License-Identifier: Apache-2.0
   kernel.hh -- the judge of the fragment.

   Purpose.  To decide, without reference to AnTT's kernels, whether a stored
   item is well typed, so far as it lies within the plain dependent fragment.
   Design.   The verdicts are asymmetrical by intent.  `verified' is given
   only when every rule used is implemented here, and everything the item
   mentions is itself verified.  Whatever is not understood is `deferred',
   never passed.
   Sources.  anthropics/rattle at 3237c14, antt/docs/kernel/core.md (the
   rules); T. Coquand, "An algorithm for type-checking dependent types"
   (1996), for bidirectional checking by evaluation.  */

#ifndef ROADRUNNER_KERNEL_HH
#define ROADRUNNER_KERNEL_HH

#include "export.hh"

namespace roadrunner
{
enum class Verdict
{
  verified,    /* Checked here, as is all that it rests on.  */
  conditional, /* Checked here, but rests on something that was not.  */
  deferred,    /* Not judged: outside the fragment, or beyond a limit.  */
  assumed,     /* An axiom, or an item with no body to check.  */
  refused      /* Found to be ill typed.  */
};

struct Judgement
{
  Verdict verdict = Verdict::deferred;
  std::string reason;
};

/* Judge every item of E in order, spending at most STEPS evaluation steps
   upon each.  The result is parallel to E.items.  */
std::vector<Judgement> judge (const Export &e, std::uint64_t steps);

/* The word for V.  */
const char *verdict_name (Verdict v);
}

#endif
