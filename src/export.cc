/* SPDX-License-Identifier: Apache-2.0
   export.cc -- see export.hh for purpose, design and sources.  */

#include "export.hh"
#include "sha256.hh"

#include <algorithm>
#include <cstring>
#include <set>
#include <unordered_map>

namespace roadrunner
{
namespace
{
/* Terms nested deeper than this are refused, lest the stack be exhausted.  */
constexpr int max_depth = 5000;

/* A bounds-checked reader of the primitives of section 1.  */
class Cursor
{
public:
  Cursor (const std::uint8_t *data, std::size_t size)
      : at_ (data), end_ (data + size) {}

  std::size_t left () const { return std::size_t (end_ - at_); }
  const std::uint8_t *position () const { return at_; }

  /* Demand that nothing be left over; WHAT names the reader's object.  */
  void finish (const char *what) const
  {
    if (at_ != end_)
      throw Malformed (std::string ("trailing bytes after ") + what);
  }
  const std::uint8_t *take (std::uint64_t n)
  {
    if (n > left ())
      throw Malformed ("unexpected end of data");
    const std::uint8_t *p = at_;
    at_ += n;
    return p;
  }
  std::uint8_t u8 () { return *take (1); }
  std::uint32_t u32 () { return std::uint32_t (little (4)); }
  std::uint64_t u64 () { return little (8); }
  std::string str ()
  {
    std::uint64_t n = u64 ();
    const std::uint8_t *p = take (n);
    return std::string (reinterpret_cast<const char *> (p), n);
  }
  Cursor bytes ()
  {
    std::uint64_t n = u64 ();
    return Cursor (take (n), n);
  }
  /* A count of things that occupy a byte apiece at the least.  Bounding it
     by what is left forbids a small file to demand a vast allocation.  */
  std::uint32_t count ()
  {
    std::uint32_t n = u32 ();
    if (n > left ())
      throw Malformed ("a count exceeds the data that remain");
    return n;
  }
  Level level (std::uint32_t params)
  {
    Level l;
    l.constant = u64 ();
    std::uint32_t k = count ();
    for (std::uint32_t i = 0; i < k; i++)
      {
        std::uint32_t p = u32 ();
        std::uint64_t n = u64 ();
        if (p >= params)
          throw Malformed ("level parameter out of range");
        if (!l.summands.empty () && l.summands.back ().first >= p)
          throw Malformed ("level not in normal form: order");
        if (n > l.constant)
          throw Malformed ("level not in normal form: saturation");
        l.summands.emplace_back (p, n);
      }
    return l;
  }
  std::vector<Level> levels (std::uint32_t params)
  {
    std::vector<Level> v (count ());
    for (Level &l : v)
      l = level (params);
    return v;
  }

private:
  std::uint64_t little (int n)
  {
    const std::uint8_t *p = take (n);
    std::uint64_t v = 0;
    for (int i = n - 1; i >= 0; i--)
      v = v << 8 | p[i];
    return v;
  }
  const std::uint8_t *at_, *end_;
};

/* Whether N children are lawful for the cubical form TAG (section 2).  */
bool
lawful_count (std::uint8_t tag, std::uint32_t n)
{
  switch (tag)
    {
    case 20: case 21: case 22: case 23: case 27: case 28: case 30:
      return n == 0;
    case 29: case 31: case 32: case 33: case 35: case 36: case 39: case 40:
      return n == 1;
    case 24: case 25: case 26: case 34: case 51:
      return n == 2;
    case 38: return n == 3;
    case 42: case 44: case 49: return n == 4;
    case 46: return n == 5;
    case 45: return n == 6;
    case 37: return n >= 2;
    case 41: return n % 2 == 0;
    case 43: case 48: return n >= 4 && n % 2 == 0;
    case 47: return n >= 4 && (n - 4) % 3 == 0;
    case 50: return n >= 4;
    case 54: return n >= 1;
    default: return false;
    }
}

/* Whether the K-th child of TAG must be a Bind.  */
bool
bound_position (std::uint8_t tag, std::size_t k)
{
  switch (tag)
    {
    case 42: case 49: case 50: return k == 2;
    case 43: case 48: return k >= 5 && k % 2 == 1;
    case 47: return k >= 5 && (k - 5) % 3 == 0;
    default: return false;
    }
}

/* Decodes the stream of one root (section 2).  The table of ordinals and the
   table of trees are fresh for each root, as the format requires.  */
class Stream
{
public:
  Stream (Cursor &in, std::deque<Term> &pool, std::uint32_t level_params)
      : in_ (in), pool_ (pool), level_params_ (level_params) {}

  /* Decode a root that stands under SCOPE variables, and its END byte.  */
  const Term *root (std::uint32_t scope)
  {
    const Term *t = node (0);
    if (in_.u8 () != 255)
      throw Malformed ("a term's stream lacks its END byte");
    if (t->tag == BIND || t->tag == EXTBODY || t->tag == SPEC)
      throw Malformed ("a bare Bind, ExtBody or Spec stands as a term");
    if (t->need > scope)
      throw Malformed ("an unbound variable");
    return t;
  }

private:
  const Term *node (int depth)
  {
    if (depth > max_depth)
      throw Malformed ("a term is nested beyond this reader's limit");
    const std::uint8_t *start = in_.position ();
    std::uint8_t tag = in_.u8 ();
    if (tag == BACK)
      {
        std::uint32_t n = in_.u32 ();
        /* A null entry is an ancestor still under construction.  */
        if (n >= seen_.size () || !seen_[n])
          throw Malformed ("a back-reference to no completed node");
        return seen_[n];
      }

    std::size_t ordinal = seen_.size ();
    seen_.push_back (nullptr);
    pool_.emplace_back ();
    Term &t = pool_.back ();  /* A deque never moves its elements.  */
    t.tag = tag;
    std::string key;  /* The node's own data, then its children's names.  */
    std::uint32_t kids = 0;
    switch (tag)
      {
      case VAR: t.index = in_.u32 (); break;
      case DEF: case DATATY: case ELIM: case RECORDTY:
        t.name = in_.str ();
        t.levels = in_.levels (level_params_);
        break;
      case LET: kids = 3; break;
      case THE: case PI: case APP: kids = 2; break;
      case LAM: case PROJ: kids = 1; break;
      case TYPE: t.levels.push_back (in_.level (level_params_)); break;
      case RECTY: case REC: kids = in_.count (); break;
      case CON:
        t.name = in_.str ();
        t.constructor = in_.str ();
        kids = in_.count ();
        break;
      case PATHCON:
        t.name = in_.str ();
        t.constructor = in_.str ();
        t.levels = in_.levels (level_params_);
        break;
      case LIT: t.name = in_.str (); t.constructor = in_.str (); break;
      case COFSYM: t.name = in_.str (); break;
      case META: throw Malformed ("a metavariable in a stored item");
      default:
        if (tag < 20 || tag > 54)
          throw Malformed ("an unknown tag " + std::to_string (tag));
        kids = in_.count ();
        if (!lawful_count (tag, kids))
          throw Malformed (std::string ("a wrong number of children for ")
                           + tag_name (tag));
      }
    key.assign (reinterpret_cast<const char *> (start),
                std::size_t (in_.position () - start));

    for (std::uint32_t k = 0; k < kids; k++)
      {
        if (tag == RECTY || tag == REC)
          {
            t.fields.push_back (in_.str ());
            key += std::to_string (t.fields.back ().size ()) + ":"
                   + t.fields.back ();
          }
        const Term *kid = node (depth + 1);
        shape (tag, k, kid);
        std::uint32_t under = binders (tag, k);
        t.need = std::max (t.need, kid->need > under ? kid->need - under : 0);
        t.kids.push_back (kid);
        key += "#" + std::to_string (reinterpret_cast<std::uintptr_t> (kid));
      }
    if (tag == PROJ)
      {
        t.name = in_.str ();
        key += t.name;
      }
    if (tag == VAR)
      {
        if (t.index == UINT32_MAX)
          throw Malformed ("a variable's index is too large");
        t.need = t.index + 1;
      }
    /* "EVERY tree that was written before under the root is one": a second
       writing in full is no canonical stream.  Equal trees therefore are
       equal pointers, which the KEY above relies upon.  */
    if (!trees_.insert (key).second)
      throw Malformed ("a repeated tree is not written as a back-reference");
    seen_[ordinal] = &t;
    return &t;
  }

  /* Refuse KID where the grammar forbids it as the K-th child of TAG.  */
  static void shape (std::uint8_t tag, std::size_t k, const Term *kid)
  {
    if (bound_position (tag, k) != (kid->tag == BIND))
      throw Malformed ("a Bind out of place");
    bool spine = kid->tag == EXT || kid->tag == EXTBODY;
    if (tag == EXT ? !spine : kid->tag == EXTBODY)
      throw Malformed ("an ExtBody out of place");
    if (tag == EXTBODY && k == 1 && kid->tag != SYS)
      throw Malformed ("an extension type's boundary is no system");
    if (tag == 50 && k == 2 && kid->kids[0]->tag != SPEC)
      throw Malformed ("a TCoe without its Spec");
    if (kid->tag == SPEC && tag != BIND)
      throw Malformed ("a Spec out of place");
    if (tag == SPEC && k == 0 && kid->tag != DATATY)
      throw Malformed ("a Spec without its sort");
  }

  Cursor &in_;
  std::deque<Term> &pool_;
  std::uint32_t level_params_;
  std::vector<const Term *> seen_;
  std::set<std::string> trees_;
};

/* The number of leading function types of T.  */
std::uint32_t
pi_count (const Term *t)
{
  std::uint32_t n = 0;
  for (; t->tag == PI; t = t->kids[1])
    n++;
  return n;
}

/* Reads the items of one file, in order.  */
class Reader
{
public:
  explicit Reader (Cursor in) : in_ (in) {}

  Export run ()
  {
    std::string magic = in_.str ();
    if (magic == "antt stored items 2, a part")
      throw Malformed ("this is a part, which vouches for nothing; "
                       "a whole session is required");
    if (magic != "antt stored items 2")
      throw Malformed ("not an export of format 2");
    out_.build = in_.str ();
    out_.made_by = in_.str ();
    out_.claims_clean = flag (in_.u8 ());
    std::uint32_t n = in_.count ();
    for (std::uint32_t i = 0; i < n; i++)
      {
        auto item = std::make_unique<Item> ();
        item->number = i;
        try
          {
            read_item (*item);
          }
        catch (const Malformed &e)
          {
            throw Malformed ("item " + std::to_string (i) + " ("
                             + item->name + "): " + e.what ());
          }
        out_.items.push_back (std::move (item));
      }
    in_.finish ("the last item");
    return std::move (out_);
  }

private:
  static bool flag (std::uint8_t b)
  {
    if (b > 1)
      throw Malformed ("a flag is neither 0 nor 1");
    return b;
  }

  void expect (Cursor &m, const char *what)
  {
    if (m.str () != what)
      throw Malformed (std::string ("expected the message \"") + what + "\"");
  }

  /* Read a digest and its message, and hold the one to the other.  */
  Cursor message ()
  {
    const std::uint8_t *stated = in_.take (32);
    Cursor m = in_.bytes ();
    Digest found = sha256 (m.position (), m.left ());
    if (std::memcmp (stated, found.data (), 32) != 0)
      throw Malformed ("a digest does not match its message");
    out_.digests++;
    return m;
  }

  const Term *root (Cursor &m, Item &it, std::uint32_t params,
                    std::uint32_t scope)
  {
    return Stream (m, it.terms, params).root (scope);
  }

  void read_item (Item &it)
  {
    std::uint8_t kind = in_.u8 ();
    if (kind < 1 || kind > 3)
      throw Malformed ("an unknown kind of item");
    it.kind = Kind (kind);
    it.name = in_.str ();
    if (in_.u32 () != it.number)
      throw Malformed ("an item bears the wrong number");
    it.admission = in_.u8 ();
    if (it.admission < 1 || it.admission > 3)
      throw Malformed ("an unknown admission");
    switch (it.kind)
      {
      case Kind::definition: definition (it); break;
      case Kind::data: data (it); break;
      case Kind::record: record (it); break;
      }
    register_names (it);
    resolve (it);
    beside (it);
  }

  void definition (Item &it)
  {
    Cursor face = message ();
    std::string head = face.str ();
    it.arity = face.u32 ();
    it.type = root (face, it, it.arity, 0);
    if (head == "antt symbol iface")
      root (face, it, 0, 0);
    else if (head != "antt def iface" && head != "antt sealed iface")
      throw Malformed ("an unknown interface message");
    face.finish ("an interface");

    Cursor body = message ();
    std::string what = body.str ();
    if (what == "antt def body")
      it.body = root (body, it, it.arity, 0);
    else if (what == "antt def assumed")
      it.body_kind = Body::assumed;
    else if (what == "antt def sealed")
      it.body_kind = Body::sealed;
    else if (what == "antt def symbol")
      it.body_kind = Body::symbol;
    else
      throw Malformed ("an unknown body message");
    body.finish ("a body");

    if ((head == "antt sealed iface") != (it.body_kind == Body::sealed)
        || (head == "antt symbol iface") != (it.body_kind == Body::symbol))
      throw Malformed ("an interface and a body of different kinds");
    if ((it.admission == 2 && it.body_kind != Body::assumed)
        || (it.admission == 1 && it.body_kind == Body::assumed))
      throw Malformed ("an admission contradicts the body's message");
  }

  void record (Item &it)
  {
    Cursor m = message ();
    expect (m, "antt record decl");
    if (m.str () != it.name)
      throw Malformed ("a record's name is not its message's");
    it.arity = m.u32 ();
    it.universe = m.level (it.arity);
    it.type = root (m, it, it.arity, 0);
    std::uint32_t np = m.count ();
    for (std::uint32_t i = 0; i < np; i++)
      {
        std::string name = m.str ();
        it.params.push_back ({ name, root (m, it, it.arity, i) });
      }
    std::uint32_t nf = m.count ();
    std::set<std::string> names;
    for (std::uint32_t i = 0; i < nf; i++)
      {
        std::string name = m.str ();
        if (!names.insert (name).second)
          throw Malformed ("a record repeats a field's name");
        it.fields.push_back ({ name, root (m, it, it.arity, np + i) });
      }
    m.finish ("a record declaration");
  }

  void data (Item &it)
  {
    Cursor m = message ();
    expect (m, "antt data decl");
    it.arity = m.u32 ();
    if (it.arity == UINT32_MAX)
      throw Malformed ("too many level parameters");
    it.universe = m.level (it.arity);
    std::uint32_t ns = m.count ();
    if (ns == 0)
      throw Malformed ("a data declaration without sorts");
    for (std::uint32_t i = 0; i < ns; i++)
      {
        Sort s;
        s.name = m.str ();
        s.indices = m.u32 ();
        s.formation = root (m, it, it.arity, 0);
        /* The motives' level is one parameter more, here alone.  */
        root (m, it, it.arity + 1, 0);
        std::uint32_t pis = pi_count (s.formation);
        if (pis < s.indices)
          throw Malformed ("a sort has fewer binders than indices");
        if (i > 0 && pis - s.indices != it.data_params)
          throw Malformed ("sorts disagree about their parameters");
        it.data_params = pis - s.indices;
        it.sorts.push_back (s);
      }
    if (it.sorts[0].name != it.name)
      throw Malformed ("a data declaration's name is not its first sort's");
    std::uint32_t nc = m.count ();
    std::set<std::string> names;
    for (std::uint32_t i = 0; i < nc; i++)
      {
        Constructor c;
        c.name = m.str ();
        if (!names.insert (c.name).second)
          throw Malformed ("a constructor's name is repeated");
        c.sort = m.u32 ();
        c.dimensions = m.u32 ();
        if (c.sort >= ns)
          throw Malformed ("a constructor of no sort");
        c.type = root (m, it, it.arity, 0);
        root (m, it, it.arity, 0);
        std::uint32_t pis = pi_count (c.type);
        if (pis < it.data_params)
          throw Malformed ("a constructor lacks its parameters");
        c.fields = pis - it.data_params;
        std::uint64_t scope = std::uint64_t (it.data_params) + c.fields
                              + c.dimensions;
        std::uint64_t open = scope + 2 * std::uint64_t (ns) + nc;
        if (open > UINT32_MAX)
          throw Malformed ("a constructor's telescope is too long");
        if (c.dimensions > 0)
          for (std::uint32_t f = m.count (); f > 0; f--)
            {
              std::uint32_t form = m.u32 (), a = m.u32 (), b = m.u32 ();
              bool good = form == 0 ? a < c.dimensions && b < 2
                                    : form == 1 && a < b && b < c.dimensions;
              if (!good)
                throw Malformed ("a face that names no face");
              root (m, it, it.arity, std::uint32_t (scope));
            }
        /* A computation rule may name the motives' level through E_s only,
           so the bound here is the declaration's own arity.  */
        root (m, it, it.arity, std::uint32_t (open));
        root (m, it, it.arity, std::uint32_t (open));
        it.constructors.push_back (c);
      }
    m.finish ("a data declaration");
  }

  /* Enter IT's names, which are unique among all definitions, sorts and
     records of a session.  */
  void register_names (const Item &it)
  {
    auto fresh = [this] (const std::string &n) {
      if (out_.definitions.count (n) || out_.records.count (n)
          || out_.sorts.count (n))
        throw Malformed ("the name " + n + " is already taken");
    };
    if (it.kind == Kind::definition)
      fresh (it.name), out_.definitions[it.name] = &it;
    else if (it.kind == Kind::record)
      fresh (it.name), out_.records[it.name] = &it;
    else
      for (std::uint32_t i = 0; i < it.sorts.size (); i++)
        fresh (it.sorts[i].name), out_.sorts[it.sorts[i].name] = { &it, i };
  }

  /* Hold every reference in IT to a declared name, with the right number of
     levels, and gather the items that IT mentions.  */
  void resolve (Item &it)
  {
    std::set<std::uint32_t> found;
    for (const Term &t : it.terms)
      {
        const Item *to = nullptr;
        std::size_t arity = 0;
        if (t.tag == DEF || t.tag == COFSYM)
          {
            auto p = out_.definitions.find (t.name);
            if (p != out_.definitions.end ())
              to = p->second;
            if (to == &it)
              throw Malformed ("a definition refers to itself");
            if (to && (to->body_kind == Body::symbol) != (t.tag == COFSYM))
              throw Malformed ("a proposition symbol is confounded with a "
                               "definition");
            arity = to ? to->arity : 0;
          }
        else if (t.tag == RECORDTY)
          {
            auto p = out_.records.find (t.name);
            if (p != out_.records.end ())
              to = p->second;
            if (to == &it)
              throw Malformed ("a record refers to itself");
            arity = to ? to->arity : 0;
          }
        else if (t.tag == DATATY || t.tag == ELIM || t.tag == CON
                 || t.tag == PATHCON)
          {
            auto p = out_.sorts.find (t.name);
            if (p != out_.sorts.end ())
              to = p->second.first;
            if (to && t.tag != CON)
              arity = std::size_t (to->arity) + (t.tag == ELIM);
            if (to && (t.tag == CON || t.tag == PATHCON))
              hold_constructor (t, *to, p->second.second);
          }
        else
          {
            has_literal_ |= t.tag == LIT;
            continue;
          }
        if (!to)
          throw Malformed ("a reference to " + t.name
                           + ", which no earlier item declares");
        if (t.levels.size () != arity)
          throw Malformed ("a wrong number of levels for " + t.name);
        if (to != &it)
          found.insert (to->number);
      }
    it.mentions.assign (found.begin (), found.end ());
  }

  static void hold_constructor (const Term &t, const Item &to,
                                std::uint32_t sort)
  {
    for (const Constructor &c : to.constructors)
      if (c.name == t.constructor && c.sort == sort)
        {
          if ((c.dimensions > 0) != (t.tag == PATHCON))
            throw Malformed ("a path constructor is confounded with a point");
          if (t.tag == CON && t.kids.size () != c.fields)
            throw Malformed ("a wrong number of fields for " + c.name);
          return;
        }
    throw Malformed ("no constructor " + t.constructor + " of " + t.name);
  }

  /* Section 5: no digest covers it.  Hold the mentions to the terms, read
     the signature for form and scope, and use none of it for typing.  */
  void beside (Item &it)
  {
    Cursor m = in_.bytes ();
    if (m.count () != it.arity)
      throw Malformed ("a wrong number of level names");
    for (std::uint32_t i = 0; i < it.arity; i++)
      m.str ();
    std::set<std::uint32_t> stated;
    for (std::uint32_t n = m.count (); n > 0; n--)
      if (!stated.insert (m.u32 ()).second)
        throw Malformed ("a mention is repeated");
    std::set<std::uint32_t> found (it.mentions.begin (), it.mentions.end ());
    bool lie = has_literal_ ? !std::includes (stated.begin (), stated.end (),
                                              found.begin (), found.end ())
                            : stated != found;
    has_literal_ = false;
    if (lie || (!stated.empty () && *stated.rbegin () >= it.number))
      throw Malformed ("the mentions are not those of the terms");
    it.mentions.assign (stated.begin (), stated.end ());

    if (it.kind == Kind::data)
      {
        std::uint32_t np = telescope (m, it, 0);
        if (np != it.data_params || m.count () != it.constructors.size ())
          throw Malformed ("a signature contradicts its declaration");
        for (const Constructor &c : it.constructors)
          {
            std::uint32_t nf = telescope (m, it, np);
            if (nf != c.fields)
              throw Malformed ("a signature contradicts its constructor");
            for (std::uint32_t i = 0; i < nf; i++)
              if (flag (m.u8 ()))
                {
                  std::uint32_t sort = m.u32 (), ys = m.u32 ();
                  if (sort >= it.sorts.size () || ys > (1u << 20))
                    throw Malformed ("a recursive field of no sort");
                  if (terms (m, it, np + i + ys) != it.sorts[sort].indices)
                    throw Malformed ("a wrong number of indices");
                }
            if (terms (m, it, np + nf) != it.sorts[c.sort].indices)
              throw Malformed ("a wrong number of target indices");
            if (c.dimensions > 0)
              {
                if (m.count () != c.dimensions)
                  throw Malformed ("a wrong number of dimensions' names");
                for (std::uint32_t i = 0; i < c.dimensions; i++)
                  m.str ();
                root (m, it, it.arity, np + nf);
                root (m, it, it.arity, 0);
              }
          }
      }
    m.finish ("an item's fields");
  }

  std::uint32_t telescope (Cursor &m, Item &it, std::uint32_t scope)
  {
    std::uint32_t n = m.count ();
    for (std::uint32_t i = 0; i < n; i++)
      m.str (), root (m, it, it.arity, scope + i);
    return n;
  }

  std::uint32_t terms (Cursor &m, Item &it, std::uint32_t scope)
  {
    std::uint32_t n = m.count ();
    for (std::uint32_t i = 0; i < n; i++)
      root (m, it, it.arity, scope);
    return n;
  }

  Cursor in_;
  Export out_;
  bool has_literal_ = false;
};
}

std::uint32_t
binders (std::uint8_t tag, std::size_t k)
{
  switch (tag)
    {
    case LET: return k == 2;
    case PI: case 34: return k == 1;
    case LAM: case BIND: case 32: case 33: case EXT: case 36: return 1;
    case RECTY: return std::uint32_t (k);
    default: return 0;
    }
}

const char *
tag_name (std::uint8_t tag)
{
  static const char *const names[] = {
    "back-reference", "Var", "Def", "Let", "The", "Type", "Pi", "Lam", "App",
    "RecTy", "Rec", "Proj", "Meta", "DataTy", "Elim", "Con", "RecordTy",
    "PathCon", "?", "?", "IType", "I0", "I1", "CofType", "CofEq", "CofAnd",
    "CofOr", "CofTop", "CofBot", "PrfType", "Prf", "Bind", "ILam", "CLam",
    "LamP", "Ext", "ExtLam", "ExtApp", "SubTy", "InS", "OutS", "Sys", "Coe",
    "HCom", "V", "VIn", "VProj", "Box", "Cap", "FCoe", "TCoe", "ExtBody",
    "Lit", "CofSym", "Spec"
  };
  return tag < sizeof names / sizeof *names ? names[tag] : "?";
}

Export
read_export (const std::vector<std::uint8_t> &bytes)
{
  return Reader (Cursor (bytes.data (), bytes.size ())).run ();
}
}
