# Check it works

## From a terminal, without a host

`examples/graph_host` publishes two gains without a window ([integration.md](integration.md) builds it). Start it for a minute, without audio:

```sh
build/src/ossia-juce/examples/graph_host/OssiaJuceGraphHost_artefacts/Release/OssiaJuceGraphHost --no-audio --seconds 60
```

It prints its ports, chosen by the system:

```text
server "ossia-juce graph host": OSC (UDP) 61001, WebSocket and HTTP 61002, http://localhost:61002/
```

From another terminal, with those two ports in `OSC` and `HTTP`, read the server and a node, write a value over OSC, and read it back a second later:

```sh
OSC=61001 HTTP=61002
curl -s "http://localhost:$HTTP/?HOST_INFO"
curl -s "http://localhost:$HTTP/bol/gain"
python3 -c 'import socket,struct,sys; s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); s.sendto(b"/bol/gain\0\0\0,f\0\0"+struct.pack(">f",-42.0),("127.0.0.1",int(sys.argv[1])))' $OSC
sleep 1
curl -s "http://localhost:$HTTP/bol/gain?VALUE"
```

The last answer is `{"VALUE":-42.0}`: the value written over OSC reached the processor, and the tree shows the value the processor took. On Windows, run the same from Git Bash, with `py` for `python3` if needed.

## OSCQuery Inspector

[OSCQuery Inspector](https://github.com/Vidvox/OSCQueryProposal) lists the servers announced over mDNS.

1. Start the standalone of your plugin (`My Gain.app`, or `ossia-juce Gain.app` from the examples): its server starts when its window opens. In a DAW, put the plugin on a track: its server starts when the DAW prepares it to play, or when its window opens.
2. The Inspector shows a server named after the plugin, `My Gain`. Its nodes: `/gain` in dB, from -60 to 12, and `/ossia-juce/instance`, `/ossia-juce/publisher` (`plugin`), `/ossia-juce/dropped`.
3. Move the gain in the plugin's window: the value follows in the Inspector.
4. Write `/gain` in the Inspector: the knob moves. In a DAW whose automation records (Touch, Latch or Write), the write is recorded as a gesture; in REAPER, only while the window of the plugin is open, unless its settings say otherwise ([Known issues](../README.md#known-issues)).
5. A second instance appears as `My Gain 2`.

## PRISM Automation

[PRISM Automation](https://gitlab.prism.cnrs.fr/labo/outils/prism-automation-plugin), 0.3.0, on another track of the same DAW, or another machine of the network:

1. Open its editor: the servers announced appear on the left, `My Gain` among them. A server that is not announced is added by typing `host:port`, its HTTP port.
2. Select the server, then the leaf `gain`, check the scale (-60 to 12) and press `BIND`.
3. Drag the bar of that slot: the gain of the plugin follows, and its host sees the gesture.

A choice (`AudioParameterChoice`, a string with `VALS`) is shown and cannot be bound: PRISM Automation binds numbers and booleans only.

## Max

With the `ossia` package for Max:

1. An `[ossia.client]` object, and the message `connect "My Gain"` (the name announced over mDNS), or `connect oscquery ws://localhost:<HTTP port>`.
2. Below it, in the same patcher, `[ossia.remote gain]`: it outputs the value of `/gain` when it changes, and a number sent to it writes `/gain`.

## When it does not work

| What you see | Why, and what to do |
|---|---|
| The server is not in the Inspector, nor in PRISM Automation | The plugin is not used yet: open its window. Its publish setting is No, or a host of the same program publishes it (`/ossia-juce/publisher` says `host`): look in the tree of that host. |
| The same, on Windows | The mDNS announcement needs the Bonjour service. Without it, give the server fixed ports (`options`, [plugin.md](plugin.md)) and add it by `host:port` in the client. |
| The same, on Linux | The announcement goes through Avahi: `avahi-daemon` must run, and `libavahi-client-dev` must have been installed before the first configure. |
| The same, from another machine | A firewall refuses the ports. On macOS, allow the standalone or the DAW when the system asks. |
| A web page gets 403, or its WebSocket does not open | The page comes from another site, or from a file: serve it from this machine, `http://localhost:8000` ([plugin.md](plugin.md#web-pages)). |
| `curl` prints nothing | Nothing listens on that port: the ports are chosen at each start, take those the program printed last. |
| A write changes nothing | The node is read only (`ACCESS` 1): an output parameter such as a meter. A value out of its range is clipped to it. |
| In REAPER, a value a client writes is not recorded, or goes back to the envelope of the parameter | The window of the plugin is closed: [Known issues](../README.md#known-issues) gives the setting. |
| A host does not load the VST3, on macOS | The bundle must be signed once every file is in it: keep the `codesign` step of [integration.md](integration.md). |
| The build stops on `alsa/asoundlib.h`, or an X11 header, on Linux | The packages JUCE asks for are missing: see [integration.md](integration.md), What it takes. |
| CMake says the module needs C++20 | `set(CMAKE_CXX_STANDARD 20)` before `juce_add_module`. |

## What has been checked, and how

| Check | Proven |
|---|---|
| From a terminal | macOS, by a script that runs these commands as written (CHANGELOG) |
| PRISM Automation | macOS, in REAPER 7.71: a slot bound to `gain`, then an envelope on that slot |
| OSCQuery Inspector, Max | by hand only; the [CHANGELOG](../CHANGELOG.md#tried) says what has been tried |
