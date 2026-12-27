/* SPDX-License-Identifier: Apache-2.0
   kernel.cc -- see kernel.hh for purpose, design and sources.

   THE TRUSTED PART.  This file, with export.cc and sha256.cc, is what an
   auditor must read.  Terms are evaluated to values in an environment;
   definitional equality is decided upon values, directed by types, so that
   the eta laws of functions and records hold.

   Implemented: variables, definitions, let, annotation, universes, functions,
   structural and declared records, formation and point constructors of data.
   Deferred: eliminators and every cubical form, paths among them.  */

#include "kernel.hh"

#include <algorithm>

namespace roadrunner
{
namespace
{
/* Thrown when an item is ill typed.  */
struct Refused : std::runtime_error
{
  using std::runtime_error::runtime_error;
};

/* Thrown when an item cannot be judged here.  */
struct Deferred : std::runtime_error
{
  using std::runtime_error::runtime_error;
};

using Levels = std::vector<Level>;
struct Value;

/* A persistent environment: index 0 is the head.  */
struct Env
{
  const Value *value;
  const Env *next;
};

/* A term, awaiting values for its variables and its level parameters.  */
struct Closure
{
  const Term *body = nullptr;
  const Env *env = nullptr;
  const Levels *levels = nullptr;
};

enum class Form
{
  variable,    /* number is a de Bruijn LEVEL; type is its type.  */
  definition,  /* item, levels.  */
  data,        /* item, number (the sort), levels.  */
  record_type, /* item, levels: a declared record, applied by `apply'.  */
  apply,       /* a, b.  */
  project,     /* a, name.  */
  universe,    /* level.  */
  function,    /* a is the domain; closure the codomain.  */
  lambda,      /* closure.  */
  telescope,   /* closure.body is the RECTY node.  */
  record,      /* names, parts.  */
  constructor  /* item, number (the constructor), parts.  */
};

struct Value
{
  Form form;
  std::uint32_t number = 0;
  const Item *item = nullptr;
  const Levels *levels = nullptr;
  const Value *a = nullptr, *b = nullptr;
  const Value *type = nullptr;
  const std::string *name = nullptr;
  const std::vector<std::string> *names = nullptr;
  Level level;
  Closure closure;
  std::vector<const Value *> parts;
  mutable const Value *forced = nullptr; /* Memo of `force'.  */
};

/* Add without overflow.  */
std::uint64_t
add (std::uint64_t a, std::uint64_t b)
{
  if (a > UINT64_MAX - b)
    throw Deferred ("a universe level beyond 64 bits");
  return a + b;
}

/* The supremum of X and Y, in normal form.  */
Level
join (const Level &x, const Level &y)
{
  Level r;
  r.constant = std::max (x.constant, y.constant);
  auto i = x.summands.begin ();
  auto j = y.summands.begin ();
  while (i != x.summands.end () || j != y.summands.end ())
    if (j == y.summands.end ()
        || (i != x.summands.end () && i->first < j->first))
      r.summands.push_back (*i++);
    else if (i == x.summands.end () || j->first < i->first)
      r.summands.push_back (*j++);
    else
      {
        r.summands.emplace_back (i->first, std::max (i->second, j->second));
        ++i, ++j;
      }
  return r;
}

/* L raised by N.  */
Level
raise (Level l, std::uint64_t n)
{
  l.constant = add (l.constant, n);
  for (auto &s : l.summands)
    s.second = add (s.second, n);
  return l;
}

/* L with ARGS for its parameters.  */
Level
instantiate (const Level &l, const Levels &args)
{
  Level r;
  r.constant = l.constant;
  for (const auto &s : l.summands)
    r = join (r, raise (args.at (s.first), s.second));
  return r;
}

/* Judges one item.  All values live in arenas that die with the judge.  */
class Judge
{
public:
  Judge (const Export &e, std::uint64_t steps) : export_ (e), left_ (steps) {}

  /* Check IT, throwing Refused or Deferred unless it is well typed.  */
  void
  run (const Item &it)
  {
    const Levels *own = identity (it.arity);
    if (it.kind == Kind::definition)
      {
        Context empty;
        universe_of (empty, it.type, own);
        check (empty, it.body, eval (it.type, nullptr, own), own);
      }
    else
      record (it, own);
  }

private:
  /* Typing context: the environment, and how many variables are in it.  */
  struct Context
  {
    const Env *env = nullptr;
    std::uint32_t depth = 0;
  };

  /* Guards the stack; every recursive function of substance holds one.  */
  class Descent
  {
  public:
    explicit Descent (Judge &j) : j_ (j)
    {
      if (++j_.depth_ > 5000)
        {
          --j_.depth_;
          throw Deferred ("the limit of nesting was met");
        }
    }
    ~Descent () { --j_.depth_; }
    Descent (const Descent &) = delete;
    Descent &operator= (const Descent &) = delete;

  private:
    Judge &j_;
  };

  /* ---- Construction of values.  ---- */

  void
  step ()
  {
    if (left_ == 0)
      throw Deferred ("the limit of steps was met");
    left_--;
  }
  Value *
  make (Form f)
  {
    step ();
    values_.emplace_back ();
    values_.back ().form = f;
    return &values_.back ();
  }
  const Env *
  bind (const Env *env, const Value *v)
  {
    envs_.push_back ({ v, env });
    return &envs_.back ();
  }
  const Levels *
  keep (Levels l)
  {
    levels_.push_back (std::move (l));
    return &levels_.back ();
  }
  /* The declaration's own parameters, each as itself.  */
  const Levels *
  identity (std::uint32_t arity)
  {
    if (arity > 10000)
      throw Deferred ("more level parameters than are handled");
    Levels l (arity);
    for (std::uint32_t i = 0; i < arity; i++)
      l[i].summands.emplace_back (i, 0);
    return keep (std::move (l));
  }
  const Levels *
  instantiate_all (const Levels &ls, const Levels *args)
  {
    Levels r;
    for (const Level &l : ls)
      r.push_back (instantiate (l, *args));
    return keep (std::move (r));
  }
  const Value *
  universe (Level l)
  {
    Value *v = make (Form::universe);
    v->level = std::move (l);
    return v;
  }
  /* A variable of TYPE, new at DEPTH.  */
  const Value *
  fresh (std::uint32_t depth, const Value *type)
  {
    Value *v = make (Form::variable);
    v->number = depth;
    v->type = type;
    return v;
  }
  Context
  extend (const Context &c, const Value *v)
  {
    return { bind (c.env, v), c.depth + 1 };
  }

  /* ---- Evaluation.  ---- */

  const Value *
  enter (const Closure &c, const Value *v)
  {
    return eval (c.body, bind (c.env, v), c.levels);
  }

  const Value *
  eval (const Term *t, const Env *env, const Levels *ls)
  {
    Descent guard (*this);
    step ();
    switch (t->tag)
      {
      case VAR:
        for (std::uint32_t i = t->index; i > 0; i--)
          env = env->next;
        return env->value;
      case DEF:
        {
          Value *v = make (Form::definition);
          v->item = export_.definitions.at (t->name);
          v->levels = instantiate_all (t->levels, ls);
          return v;
        }
      case DATATY:
        {
          Value *v = make (Form::data);
          auto s = export_.sorts.at (t->name);
          v->item = s.first;
          v->number = s.second;
          v->levels = instantiate_all (t->levels, ls);
          return v;
        }
      case RECORDTY:
        {
          Value *v = make (Form::record_type);
          v->item = export_.records.at (t->name);
          v->levels = instantiate_all (t->levels, ls);
          return v;
        }
      case LET:
        return eval (t->kids[2], bind (env, eval (t->kids[1], env, ls)), ls);
      case THE:
        return eval (t->kids[1], env, ls);
      case TYPE:
        return universe (instantiate (t->levels[0], *ls));
      case PI:
        {
          const Value *domain = eval (t->kids[0], env, ls);
          Value *v = make (Form::function);
          v->a = domain;
          v->closure = { t->kids[1], env, ls };
          return v;
        }
      case LAM:
        {
          Value *v = make (Form::lambda);
          v->closure = { t->kids[0], env, ls };
          return v;
        }
      case APP:
        {
          const Value *f = eval (t->kids[0], env, ls);
          return apply (f, eval (t->kids[1], env, ls));
        }
      case RECTY:
        {
          Value *v = make (Form::telescope);
          v->closure = { t, env, ls };
          return v;
        }
      case REC:
      case CON:
        {
          std::vector<const Value *> parts;
          for (const Term *k : t->kids)
            parts.push_back (eval (k, env, ls));
          Value *v = make (t->tag == REC ? Form::record : Form::constructor);
          v->parts = std::move (parts);
          if (t->tag == REC)
            v->names = &t->fields;
          else
            {
              v->item = export_.sorts.at (t->name).first;
              v->number = constructor (*v->item, t->constructor);
            }
          return v;
        }
      case PROJ:
        return project (eval (t->kids[0], env, ls), &t->name);
      default:
        throw Deferred (std::string ("uses ") + tag_name (t->tag));
      }
  }

  static std::uint32_t
  constructor (const Item &it, const std::string &name)
  {
    for (std::uint32_t i = 0; i < it.constructors.size (); i++)
      if (it.constructors[i].name == name)
        return i;
    throw Refused ("no constructor " + name);
  }

  const Value *
  apply (const Value *f, const Value *x)
  {
    if (f->form == Form::lambda)
      return enter (f->closure, x);
    Value *v = make (Form::apply);
    v->a = f;
    v->b = x;
    return v;
  }

  const Value *
  project (const Value *r, const std::string *name)
  {
    if (r->form == Form::record)
      return part (r, *name);
    Value *v = make (Form::project);
    v->a = r;
    v->name = name;
    return v;
  }

  static const Value *
  part (const Value *r, const std::string &name)
  {
    for (std::size_t i = 0; i < r->parts.size (); i++)
      if ((*r->names)[i] == name)
        return r->parts[i];
    throw Refused ("no field " + name);
  }

  /* Bring V to weak head normal form, unfolding definitions.  A definition
     without a body is inert if it is an axiom; a seal or a symbol belongs to
     a part of the theory that is not implemented.  */
  const Value *
  force (const Value *v)
  {
    if (v->forced)
      return v->forced;
    Descent guard (*this);
    const Value *r = v;
    if (v->form == Form::definition)
      {
        if (v->item->body_kind == Body::term)
          r = force (eval (v->item->body, nullptr, v->levels));
        else if (v->item->body_kind != Body::assumed)
          throw Deferred ("computes with the sealed constant "
                          + v->item->name);
      }
    else if (v->form == Form::apply || v->form == Form::project)
      {
        const Value *head = force (v->a);
        if (v->form == Form::apply && head->form == Form::lambda)
          r = force (enter (head->closure, v->b));
        else if (v->form == Form::project && head->form == Form::record)
          r = force (part (head, *v->name));
        else if (head != v->a)
          {
            Value *n = make (v->form);
            n->a = head;
            n->b = v->b;
            n->name = v->name;
            n->forced = n;
            r = n;
          }
      }
    v->forced = r;
    return r;
  }

  /* ---- Records, structural and declared, seen alike.  ---- */

  /* A record type opened: its fields, and the scope of the first.  */
  struct Opened
  {
    bool is_record = false;
    std::vector<const std::string *> names;
    std::vector<const Term *> types;
    const Env *env = nullptr;
    const Levels *levels = nullptr;
  };

  /* Open T, which must be forced.  */
  Opened
  open (const Value *t)
  {
    Opened o;
    if (t->form == Form::telescope)
      {
        o.is_record = true;
        o.env = t->closure.env;
        o.levels = t->closure.levels;
        const Term *node = t->closure.body;
        for (std::size_t i = 0; i < node->kids.size (); i++)
          {
            o.names.push_back (&node->fields[i]);
            o.types.push_back (node->kids[i]);
          }
        return o;
      }
    std::vector<const Value *> args;
    const Value *head = spine (t, args);
    if (head->form == Form::record_type
        && args.size () == head->item->params.size ())
      {
        o.is_record = true;
        o.levels = head->levels;
        for (const Value *a : args)
          o.env = bind (o.env, a);
        for (const Entry &f : head->item->fields)
          {
            o.names.push_back (&f.name);
            o.types.push_back (f.type);
          }
      }
    return o;
  }

  /* The head of the application V; its arguments go to ARGS, in order.  */
  const Value *
  spine (const Value *v, std::vector<const Value *> &args)
  {
    while (v->form == Form::apply)
      {
        args.push_back (v->b);
        v = force (v->a);
      }
    std::reverse (args.begin (), args.end ());
    return v;
  }

  /* The type of R's field NAME, where O is R's type opened.  */
  const Value *
  field_type (const Opened &o, const Value *r, const std::string &name)
  {
    const Env *env = o.env;
    for (std::size_t i = 0; i < o.names.size (); i++)
      {
        if (*o.names[i] == name)
          return eval (o.types[i], env, o.levels);
        env = bind (env, project (r, o.names[i]));
      }
    throw Refused ("no field " + name);
  }

  /* ---- Definitional equality.  ---- */

  /* Whether A and B, both of type T, are equal.  */
  bool
  equal (std::uint32_t d, const Value *t, const Value *a, const Value *b)
  {
    if (a == b)
      return true;
    Descent guard (*this);
    t = force (t);
    if (t->form == Form::function)
      {
        const Value *x = fresh (d, t->a);
        return equal (d + 1, enter (t->closure, x), apply (a, x),
                      apply (b, x));
      }
    if (t->form == Form::universe)
      return equal_types (d, a, b);
    Opened o = open (t);
    if (o.is_record)
      {
        const Env *env = o.env;
        for (std::size_t i = 0; i < o.names.size (); i++)
          {
            const Value *p = project (a, o.names[i]);
            if (!equal (d, eval (o.types[i], env, o.levels), p,
                        project (b, o.names[i])))
              return false;
            env = bind (env, p);
          }
        return true;
      }

    std::vector<const Value *> args;
    const Value *head = spine (t, args);
    if (head->form == Form::data)
      {
        /* core.md: elements of a type with no constructor and no index are
           equal.  Constructors of other sorts do not count.  */
        const Item &it = *head->item;
        bool inhabited = it.sorts[head->number].indices > 0;
        for (const Constructor &c : it.constructors)
          inhabited |= c.sort == head->number;
        if (!inhabited)
          return true;
        a = force (a);
        b = force (b);
        if (a->form == Form::constructor && b->form == Form::constructor)
          return a->item == b->item && a->number == b->number
                 && equal_fields (d, *head, args, a, b);
      }
    return equal_neutral (d, a, b) != nullptr;
  }

  /* Whether the constructor terms A and B agree field by field, at the data
     type HEAD applied to ARGS.  */
  bool
  equal_fields (std::uint32_t d, const Value &head,
                const std::vector<const Value *> &args, const Value *a,
                const Value *b)
  {
    const Value *t = constructor_type (head, args, a->number);
    for (std::size_t i = 0; i < a->parts.size (); i++)
      {
        t = force (t);
        if (t->form != Form::function)
          throw Refused ("a constructor with too many fields");
        if (!equal (d, t->a, a->parts[i], b->parts[i]))
          return false;
        t = enter (t->closure, a->parts[i]);
      }
    return true;
  }

  /* Constructor K's type at the levels of HEAD and the parameters among
     ARGS.  */
  const Value *
  constructor_type (const Value &head, const std::vector<const Value *> &args,
                    std::uint32_t k)
  {
    const Value *t
        = eval (head.item->constructors[k].type, nullptr, head.levels);
    for (std::uint32_t i = 0; i < head.item->data_params; i++)
      {
        t = force (t);
        if (t->form != Form::function || i >= args.size ())
          throw Refused ("a data type lacks its parameters");
        t = enter (t->closure, args[i]);
      }
    return t;
  }

  /* Whether the types A and B are equal.  */
  bool
  equal_types (std::uint32_t d, const Value *a, const Value *b)
  {
    if (a == b)
      return true;
    Descent guard (*this);
    a = force (a);
    b = force (b);
    if (a->form != b->form)
      return false;
    if (a->form == Form::universe)
      return a->level == b->level;
    if (a->form == Form::function)
      {
        if (!equal_types (d, a->a, b->a))
          return false;
        const Value *x = fresh (d, a->a);
        return equal_types (d + 1, enter (a->closure, x),
                            enter (b->closure, x));
      }
    if (a->form == Form::telescope)
      {
        Opened p = open (a), q = open (b);
        if (p.names.size () != q.names.size ())
          return false;
        const Env *ep = p.env, *eq = q.env;
        for (std::size_t i = 0; i < p.names.size (); i++)
          {
            if (*p.names[i] != *q.names[i])
              return false;
            const Value *t = eval (p.types[i], ep, p.levels);
            if (!equal_types (d, t, eval (q.types[i], eq, q.levels)))
              return false;
            const Value *x = fresh (d++, t);
            ep = bind (ep, x);
            eq = bind (eq, x);
          }
        return true;
      }
    return equal_neutral (d, a, b) != nullptr;
  }

  /* If the neutral values A and B are equal, their common type; else null. */
  const Value *
  equal_neutral (std::uint32_t d, const Value *a, const Value *b)
  {
    Descent guard (*this);
    a = force (a);
    b = force (b);
    if (a->form != b->form)
      return nullptr;
    switch (a->form)
      {
      case Form::variable:
        return a->number == b->number ? a->type : nullptr;
      case Form::definition:
      case Form::data:
      case Form::record_type:
        if (a->item != b->item || a->number != b->number
            || !(*a->levels == *b->levels))
          return nullptr;
        return head_type (a);
      case Form::apply:
        {
          const Value *t = equal_neutral (d, a->a, b->a);
          if (!t)
            return nullptr;
          t = force (t);
          if (t->form != Form::function)
            throw Refused ("an application of what is no function");
          return equal (d, t->a, a->b, b->b) ? enter (t->closure, a->b)
                                             : nullptr;
        }
      case Form::project:
        {
          const Value *t = equal_neutral (d, a->a, b->a);
          if (!t || *a->name != *b->name)
            return nullptr;
          return field_type (open (force (t)), a->a, *a->name);
        }
      default:
        return nullptr;
      }
  }

  /* The declared type of the constant V.  */
  const Value *
  head_type (const Value *v)
  {
    const Term *t = v->form == Form::data ? v->item->sorts[v->number].formation
                                          : v->item->type;
    return eval (t, nullptr, v->levels);
  }

  /* ---- Typing.  ---- */

  /* The level of the universe that the type T inhabits.  */
  Level
  universe_of (const Context &c, const Term *t, const Levels *ls)
  {
    const Value *k = force (infer (c, t, ls));
    if (k->form != Form::universe)
      throw Refused (std::string (tag_name (t->tag))
                     + " stands where a type is due");
    return k->level;
  }

  const Value *
  infer (const Context &c, const Term *t, const Levels *ls)
  {
    Descent guard (*this);
    switch (t->tag)
      {
      case VAR:
        {
          const Env *e = c.env;
          for (std::uint32_t i = t->index; i > 0; i--)
            e = e->next;
          return types_.at (e);
        }
      case DEF:
      case DATATY:
      case RECORDTY:
        return head_type (eval (t, c.env, ls));
      case LET:
        return infer (let (c, t, ls), t->kids[2], ls);
      case THE:
        {
          universe_of (c, t->kids[0], ls);
          const Value *type = eval (t->kids[0], c.env, ls);
          check (c, t->kids[1], type, ls);
          return type;
        }
      case TYPE:
        return universe (raise (instantiate (t->levels[0], *ls), 1));
      case PI:
        {
          Level l = universe_of (c, t->kids[0], ls);
          Context inner = assume (c, eval (t->kids[0], c.env, ls));
          return universe (join (l, universe_of (inner, t->kids[1], ls)));
        }
      case RECTY:
        {
          Level l;
          Context inner = c;
          for (std::size_t i = 0; i < t->kids.size (); i++)
            {
              for (std::size_t j = 0; j < i; j++)
                if (t->fields[i] == t->fields[j])
                  throw Refused ("a record type repeats a field's name");
              l = join (l, universe_of (inner, t->kids[i], ls));
              inner = assume (inner, eval (t->kids[i], inner.env, ls));
            }
          return universe (l);
        }
      case APP:
        {
          const Value *f = force (infer (c, t->kids[0], ls));
          if (f->form != Form::function)
            throw Refused ("an application of what is no function");
          check (c, t->kids[1], f->a, ls);
          return enter (f->closure, eval (t->kids[1], c.env, ls));
        }
      case PROJ:
        {
          Opened o = open (force (infer (c, t->kids[0], ls)));
          if (!o.is_record)
            throw Refused ("a projection from what is no record");
          return field_type (o, eval (t->kids[0], c.env, ls), t->name);
        }
      case LAM:
      case REC:
      case CON:
        throw Refused (std::string (tag_name (t->tag))
                       + " stands where a type must be inferred");
      default:
        throw Deferred (std::string ("uses ") + tag_name (t->tag));
      }
  }

  void
  check (const Context &c, const Term *t, const Value *type, const Levels *ls)
  {
    Descent guard (*this);
    if (t->tag == LET)
      return check (let (c, t, ls), t->kids[2], type, ls);
    if (t->tag != LAM && t->tag != REC && t->tag != CON)
      {
        if (!equal_types (c.depth, infer (c, t, ls), type))
          throw Refused (std::string (tag_name (t->tag))
                         + " has another type than the one required");
        return;
      }
    type = force (type);
    if (t->tag == LAM)
      {
        if (type->form != Form::function)
          throw Refused ("a function stands where none is due");
        Context inner = assume (c, type->a);
        check (inner, t->kids[0], enter (type->closure, inner.env->value), ls);
      }
    else if (t->tag == REC)
      {
        Opened o = open (type);
        if (!o.is_record || o.names.size () != t->kids.size ())
          throw Refused ("a record that does not fit its type");
        const Env *env = o.env;
        for (std::size_t i = 0; i < t->kids.size (); i++)
          {
            if (*o.names[i] != t->fields[i])
              throw Refused ("a record's fields are misnamed or misplaced");
            check (c, t->kids[i], eval (o.types[i], env, o.levels), ls);
            env = bind (env, eval (t->kids[i], c.env, ls));
          }
      }
    else
      {
        std::vector<const Value *> args;
        const Value *head = spine (type, args);
        auto sort = export_.sorts.at (t->name);
        if (head->form != Form::data || head->item != sort.first
            || head->number != sort.second)
          throw Refused ("a constructor of another type");
        const Value *k = constructor_type (
            *head, args, constructor (*head->item, t->constructor));
        for (const Term *field : t->kids)
          {
            k = force (k);
            if (k->form != Form::function)
              throw Refused ("a constructor with too many fields");
            check (c, field, k->a, ls);
            k = enter (k->closure, eval (field, c.env, ls));
          }
        if (!equal_types (c.depth, k, type))
          throw Refused ("a constructor at other indices than required");
      }
  }

  /* C extended by a new variable of TYPE.  */
  Context
  assume (const Context &c, const Value *type)
  {
    Context r = extend (c, fresh (c.depth, type));
    types_[r.env] = type;
    return r;
  }

  /* C extended by T's definiens, once that is checked.  */
  Context
  let (const Context &c, const Term *t, const Levels *ls)
  {
    universe_of (c, t->kids[0], ls);
    const Value *type = eval (t->kids[0], c.env, ls);
    check (c, t->kids[1], type, ls);
    Context r = extend (c, eval (t->kids[1], c.env, ls));
    types_[r.env] = type;
    return r;
  }

  /* Check a record's declaration: its telescope is well formed, its fields
     fit its universe, and its formation is the one its parameters give.  */
  void
  record (const Item &it, const Levels *own)
  {
    Context c;
    universe_of (c, it.type, own);
    const Value *formation = eval (it.type, nullptr, own);
    for (const Entry &p : it.params)
      {
        universe_of (c, p.type, own);
        const Value *type = eval (p.type, c.env, own);
        formation = force (formation);
        if (formation->form != Form::function
            || !equal_types (c.depth, formation->a, type))
          throw Refused ("a record's formation contradicts its parameters");
        c = assume (c, type);
        formation = enter (formation->closure, c.env->value);
      }
    formation = force (formation);
    if (formation->form != Form::universe
        || !(formation->level == it.universe))
      throw Refused ("a record's formation contradicts its universe");
    for (const Entry &f : it.fields)
      {
        Level l = universe_of (c, f.type, own);
        if (!(join (l, it.universe) == it.universe))
          throw Refused ("the field " + f.name
                         + " is too large for its record's universe");
        c = assume (c, eval (f.type, c.env, own));
      }
  }

  const Export &export_;
  std::uint64_t left_;
  int depth_ = 0;
  std::deque<Value> values_;
  std::deque<Env> envs_;
  std::deque<Levels> levels_;
  std::map<const Env *, const Value *> types_; /* Of each variable.  */
};
}

std::vector<Judgement>
judge (const Export &e, std::uint64_t steps)
{
  std::vector<Judgement> out;
  for (const auto &item : e.items)
    {
      const Item &it = *item;
      Judgement j;
      if (it.kind == Kind::definition && it.body_kind == Body::assumed)
        j = { Verdict::assumed, "an axiom: it has no proof" };
      else if (it.kind == Kind::definition && it.body_kind != Body::term)
        j = { Verdict::deferred, "a sealed constant or its symbol" };
      else if (it.kind == Kind::data)
        j = { Verdict::deferred, "a data declaration, not derived here" };
      else
        try
          {
            Judge (e, steps).run (it);
            j.verdict = Verdict::verified;
            for (std::uint32_t m : it.mentions)
              if (out[m].verdict != Verdict::verified)
                {
                  j.verdict = Verdict::conditional;
                  j.reason += (j.reason.empty () ? "rests on " : ", ")
                              + e.items[m]->name;
                }
          }
        catch (const Refused &x)
          {
            j = { Verdict::refused, x.what () };
          }
        catch (const Deferred &x)
          {
            j = { Verdict::deferred, x.what () };
          }
      out.push_back (std::move (j));
    }
  return out;
}

const char *
verdict_name (Verdict v)
{
  switch (v)
    {
    case Verdict::verified:
      return "verified";
    case Verdict::conditional:
      return "conditional";
    case Verdict::deferred:
      return "deferred";
    case Verdict::assumed:
      return "assumed";
    case Verdict::refused:
      return "REFUSED";
    }
  return "?";
}
}
