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
class input_flags
{
public:
  // While a value of the inlet is pushed
  class scope
  {
  public:
    scope(input_flags& f, bool set)
        : m_flags{f}
    {
      m_flags.m_inputting = true;
      if(set)
        m_flags.m_set = true;
    }
    ~scope()
    {
      m_flags.m_inputting = false;
      m_flags.m_set = false;
    }
    scope(const scope&) = delete;
    scope& operator=(const scope&) = delete;

  private:
    input_flags& m_flags;
  };

  // A value of the inlet is being pushed
  bool inputting() const noexcept { return m_inputting; }
  // ... with "set"
  bool setting() const noexcept { return m_set; }

private:
  bool m_inputting{};
  bool m_set{};
};
}
}
