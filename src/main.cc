/* SPDX-License-Identifier: Apache-2.0
   main.cc -- the command.

   Purpose.  To read an export, to judge it, and to report the outcome in
   words and in the exit status.
   Design.   Success (0) is reserved for a file every item of which was
   verified.  A sound but partial result has a status of its own (3), so that
   no script can mistake `not refuted' for `proved'.
   Sources.  GNU Coding Standards, "Command-Line Interfaces" and "Formatting
   Error Messages".  */

#include "kernel.hh"

#include <getopt.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <new>

namespace
{
const char *program_name = "roadrunner";

enum Status { all_verified = 0, found_refused = 1, trouble = 2, partial = 3 };

void
usage (std::FILE *to)
{
  std::fprintf (to, "Usage: %s [OPTION]... FILE\n", program_name);
  std::fputs ("\
Audit FILE, an export written by antt-export, independently of AnTT.\n\
\n\
  -q, --quiet         print the summary alone\n\
  -s, --step-limit=N  spend at most N steps on each item (default 2000000)\n\
  -h, --help          display this help and exit\n\
  -V, --version       output version information and exit\n\
\n\
Exit status:\n\
  0  every item was verified\n\
  1  some item was refused as ill typed\n\
  2  FILE is unreadable or malformed, or the usage was wrong\n\
  3  nothing was refused, but not every item was verified\n", to);
}

/* S with its control bytes escaped, for names in a file may be hostile.  */
std::string
printable (const std::string &s)
{
  std::string r;
  for (unsigned char ch : s)
    if (ch < 0x20 || ch == 0x7f)
      {
        char buf[8];
        std::snprintf (buf, sizeof buf, "\\x%02x", ch);
        r += buf;
      }
    else
      r += char (ch);
  return r;
}
}

int
main (int argc, char **argv)
{
  using namespace roadrunner;
  static const option longopts[] = {
    { "quiet", no_argument, nullptr, 'q' },
    { "step-limit", required_argument, nullptr, 's' },
    { "help", no_argument, nullptr, 'h' },
    { "version", no_argument, nullptr, 'V' },
    { nullptr, 0, nullptr, 0 }
  };
  bool quiet = false;
  std::uint64_t steps = 2000000;
  int opt;
  while ((opt = getopt_long (argc, argv, "qs:hV", longopts, nullptr)) != -1)
    switch (opt)
      {
      case 'q': quiet = true; break;
      case 's':
        {
          char *end;
          errno = 0;
          steps = std::strtoull (optarg, &end, 10);
          if (errno || *end || *optarg < '0' || *optarg > '9')
            {
              std::fprintf (stderr, "%s: invalid step limit: %s\n",
                            program_name, optarg);
              return trouble;
            }
          break;
        }
      case 'h': usage (stdout); return 0;
      case 'V': std::puts ("roadrunner 0.1.0"); return 0;
      default: usage (stderr); return trouble;
      }
  if (optind + 1 != argc)
    {
      usage (stderr);
      return trouble;
    }

  const char *path = argv[optind];
  std::ifstream in (path, std::ios::binary);
  std::vector<std::uint8_t> bytes ((std::istreambuf_iterator<char> (in)),
                                   std::istreambuf_iterator<char> ());
  if (!in.is_open () || in.bad ())
    {
      std::fprintf (stderr, "%s: %s: cannot be read\n", program_name, path);
      return trouble;
    }

  try
    {
      Export e = read_export (bytes);
      std::vector<Judgement> js = judge (e, steps);
      std::size_t tally[5] = {};
      for (std::size_t i = 0; i < js.size (); i++)
        {
          tally[int (js[i].verdict)]++;
          if (!quiet)
            std::printf ("%-12s %s%s%s\n", verdict_name (js[i].verdict),
                         printable (e.items[i]->name).c_str (),
                         js[i].reason.empty () ? "" : "  -- ",
                         printable (js[i].reason).c_str ());
        }
      std::printf ("%zu items, %zu digests recomputed: %zu verified, "
                   "%zu conditional, %zu deferred, %zu assumed, "
                   "%zu refused\n",
                   js.size (), e.digests, tally[0], tally[1], tally[2],
                   tally[3], tally[4]);
      if (std::fflush (stdout) != 0)
        {
          std::fprintf (stderr, "%s: write error\n", program_name);
          return trouble;
        }
      if (tally[int (Verdict::refused)])
        return found_refused;
      return tally[int (Verdict::verified)] == js.size () ? all_verified
                                                          : partial;
    }
  catch (const Malformed &x)
    {
      std::fprintf (stderr, "%s: %s: malformed: %s\n", program_name, path,
                    printable (x.what ()).c_str ());
      return trouble;
    }
  catch (const std::bad_alloc &)
    {
      std::fprintf (stderr, "%s: memory exhausted\n", program_name);
      return trouble;
    }
}
