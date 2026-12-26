// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once
#include <QObject>

namespace ossia::qt
{
struct protocols_sender
{
};
template <typename T, typename F>
void run_async(T*, F&& f, Qt::ConnectionType)
{
  f();
}
}
