/* SPDX-License-Identifier: Apache-2.0
   export.hh -- the reader of AnTT's export format.

   Purpose.  To turn a file of "antt stored items 2" into terms, refusing
   whatever departs from the published format.
   Design.   Everything a digest covers is hashed before it is decoded.  A
   decoded item keeps its own terms in a deque, so that destruction is flat
   however deep a term may be.  What no digest covers (names, admissions,
   mentions, signatures) is held to the hashed terms where that is possible;
   docs in README.md say what remains believed.
   Sources.  anthropics/rattle at 3237c14, antt/docs/export-format.md,
   sections 1 to 5.  No line of AnTT's own reader or kernels was consulted
   in the writing of this one.  */

#ifndef ROADRUNNER_EXPORT_HH
#define ROADRUNNER_EXPORT_HH

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace roadrunner
{
/* Thrown when a file departs from the format.  */
struct Malformed : std::runtime_error
{
  using std::runtime_error::runtime_error;
};

/* A universe level in normal form: max (constant, p1 + n1, ...), with the
   parameters strictly increasing and CONSTANT at least every offset.  */
struct Level
{
  std::uint64_t constant = 0;
  std::vector<std::pair<std::uint32_t, std::uint64_t> > summands;
  bool
  operator== (const Level &o) const
  {
    return constant == o.constant && summands == o.summands;
  }
};

/* The tags of section 2 that this program names.  */
enum Tag : std::uint8_t
{
  BACK = 0,
  VAR = 1,
  DEF = 2,
  LET = 3,
  THE = 4,
  TYPE = 5,
  PI = 6,
  LAM = 7,
  APP = 8,
  RECTY = 9,
  REC = 10,
  PROJ = 11,
  META = 12,
  DATATY = 13,
  ELIM = 14,
  CON = 15,
  RECORDTY = 16,
  PATHCON = 17,
  BIND = 31,
  EXT = 35,
  SYS = 41,
  EXTBODY = 51,
  LIT = 52,
  COFSYM = 53,
  SPEC = 54
};

/* One node of a term.  Variables are de Bruijn indices.  */
struct Term
{
  std::uint8_t tag = 0;
  std::uint32_t index = 0;         /* VAR.  */
  std::string name;                /* Definition, sort, record, field.  */
  std::string constructor;         /* CON, PATHCON.  */
  std::vector<Level> levels;       /* TYPE has exactly one.  */
  std::vector<std::string> fields; /* RECTY, REC.  */
  std::vector<const Term *> kids;
  std::uint32_t need = 0; /* Enclosing binders that its variables require.  */
};

/* An entry of a telescope.  */
struct Entry
{
  std::string name;
  const Term *type = nullptr;
};

struct Sort
{
  std::string name;
  std::uint32_t indices = 0;
  const Term *formation = nullptr;
};

struct Constructor
{
  std::string name;
  std::uint32_t sort = 0;
  std::uint32_t dimensions = 0;
  std::uint32_t fields = 0; /* Derived from TYPE, not from section 5.  */
  const Term *type = nullptr;
};

enum class Kind
{
  definition = 1,
  data = 2,
  record = 3
};
enum class Body
{
  term,
  assumed,
  sealed,
  symbol
};

/* One stored item.  */
struct Item
{
  Kind kind = Kind::definition;
  std::string name;
  std::uint32_t number = 0;
  std::uint8_t admission = 0; /* 1 checked, 2 assumed, 3 on trust.  */
  std::uint32_t arity = 0;    /* Level parameters.  */
  const Term *type = nullptr; /* A definition's type, a record's formation. */
  Body body_kind = Body::term;
  const Term *body = nullptr;
  Level universe;                    /* Declarations.  */
  std::vector<Entry> params, fields; /* Records.  */
  std::vector<Sort> sorts;           /* Data.  */
  std::vector<Constructor> constructors;
  std::uint32_t data_params = 0;
  std::vector<std::uint32_t> mentions;
  std::deque<Term> terms; /* Owns every term above.  */
};

/* A whole export.  */
struct Export
{
  std::string build, made_by;
  bool claims_clean = false;
  std::size_t digests = 0; /* How many digests were recomputed.  */
  std::vector<std::unique_ptr<Item> > items;
  std::map<std::string, const Item *> definitions, records;
  std::map<std::string, std::pair<const Item *, std::uint32_t> > sorts;
};

/* Read an export from BYTES.  Throw Malformed upon any departure.  */
Export read_export (const std::vector<std::uint8_t> &bytes);

/* How many variables the K-th child of a node with TAG stands under.  */
std::uint32_t binders (std::uint8_t tag, std::size_t k);

/* The name of TAG's form, for messages.  */
const char *tag_name (std::uint8_t tag);
}

#endif
