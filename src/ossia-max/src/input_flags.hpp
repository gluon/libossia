// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
#pragma once

namespace ossia
{
namespace max_binding
{
// What the inlet of a parameter or a remote is doing: a value pushed from
// it, and whether that value came with "set". The callbacks of the
// parameter read them to tell the inlet's own value from one of the
// network: a "set" is not put out of the value outlet, and @hold does not
// hold the inlet's own value. Independent of the Max API.
//
// Those of the thread that reads them: under Overdrive, Max feeds an inlet
// on its scheduler thread as well as on its main thread, and the network
// calls back on either. The callbacks of the inlet's own value run on the
// thread that pushes it; a value of the network called back on another
// thread meanwhile is not the inlet's.
class input_flags
{
public:
  // While a value of the inlet is pushed, on this thread
  class scope
  {
  public:
    scope(const input_flags& f, bool set)
        : m_flags{&f}
        , m_set{set}
        , m_up{top()}
    {
      top() = this;
    }
    ~scope() { top() = m_up; }
    scope(const scope&) = delete;
    scope& operator=(const scope&) = delete;

  private:
    friend class input_flags;
    const input_flags* m_flags;
    bool m_set;
    const scope* m_up;
  };

  // A value of the inlet is being pushed on this thread
  bool inputting() const noexcept
  {
    for(auto s = top(); s; s = s->m_up)
      if(s->m_flags == this)
        return true;
    return false;
  }
  // ... with "set": the innermost push of this inlet on this thread says
  bool setting() const noexcept
  {
    for(auto s = top(); s; s = s->m_up)
      if(s->m_flags == this)
        return s->m_set;
    return false;
  }

private:
  static const scope*& top() noexcept
  {
    static thread_local const scope* t{};
    return t;
  }
};
}
}
