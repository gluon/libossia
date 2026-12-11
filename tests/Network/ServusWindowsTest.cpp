// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

// Under Windows, Servus asks the service manager whether Bonjour runs, and
// announces nothing when it does not. An ssh session or a scheduled task may
// not ask: Bonjour is there all the same.
#include <winsock2.h>
#include <windows.h>
#include <winsvc.h>

#include <servus/servus.h>
// Of Servus, and of Catch
#undef WARN

#include "include_catch.hpp"

#include <sstream>
#include <string>

namespace
{
// While it lives, its thread may do what everyone and every authenticated
// user may, and nothing more: talk to the service manager, but not ask about
// a service whose descriptor is the default one, or names an account.
struct restricted_thread
{
  bool restricted{};
  restricted_thread()
  {
    HANDLE process{}, token{};
    if(!OpenProcessToken(
           GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_IMPERSONATE | TOKEN_QUERY, &process))
      return;
    BYTE everyone[SECURITY_MAX_SID_SIZE], users[SECURITY_MAX_SID_SIZE];
    DWORD everyone_size = sizeof(everyone), users_size = sizeof(users);
    if(CreateWellKnownSid(WinWorldSid, nullptr, everyone, &everyone_size)
       && CreateWellKnownSid(WinAuthenticatedUserSid, nullptr, users, &users_size))
    {
      SID_AND_ATTRIBUTES only[] = {{everyone, 0}, {users, 0}};
      if(CreateRestrictedToken(process, 0, 0, nullptr, 0, nullptr, 2, only, &token))
      {
        restricted = ImpersonateLoggedOnUser(token);
        CloseHandle(token);
      }
    }
    CloseHandle(process);
  }
  ~restricted_thread()
  {
    if(restricted)
      RevertToSelf();
  }
};

// The question Servus asks: the error of the service manager, then of the
// service, 0 for none
struct answer
{
  DWORD manager{}, service{};
};
answer ask_about_bonjour()
{
  answer error;
  SC_HANDLE manager
      = OpenSCManagerW(nullptr, SERVICES_ACTIVE_DATABASEW, SC_MANAGER_CONNECT);
  if(!manager)
  {
    error.manager = GetLastError();
    return error;
  }
  if(SC_HANDLE service = OpenServiceW(manager, L"Bonjour Service", SERVICE_QUERY_STATUS))
    CloseServiceHandle(service);
  else
    error.service = GetLastError();
  CloseServiceHandle(manager);
  return error;
}
}

TEST_CASE("Servus: Bonjour is used where its state may not be asked for", "[servus]")
{
  if(ask_about_bonjour().service == ERROR_SERVICE_DOES_NOT_EXIST)
    SKIP("Bonjour is not installed here");

  answer error;
  std::ostringstream instance;
  {
    restricted_thread session;
    REQUIRE(session.restricted);
    error = ask_about_bonjour();
    instance << servus::Servus{"_ossia-test._tcp"};
  }
  // Else the test shows nothing
  REQUIRE(error.manager == 0);
  REQUIRE(error.service == ERROR_ACCESS_DENIED);
  INFO(instance.str());
  CHECK(instance.str().find("dnssd") != std::string::npos);
}
