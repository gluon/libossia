{
 "patcher": {
  "fileversion": 1,
  "appversion": {
   "major": 9,
   "minor": 2,
   "revision": 0,
   "architecture": "x64",
   "modernui": 1
  },
  "classnamespace": "box",
  "rect": [
   80,
   80,
   900,
   700
  ],
  "showrootpatcherontab": 0,
  "showontab": 0,
  "autosave": 0,
  "boxes": [
   {
    "box": {
     "id": "c",
     "maxclass": "comment",
     "numinlets": 0,
     "numoutlets": 0,
     "outlettype": [],
     "patching_rect": [
      20,
      10,
      760,
      22
     ],
     "text": "tests/Max/check_threads.py remote: a remote of threads_stream, @deferset 1, closed after 150 to 250 ms"
    }
   },
   {
    "box": {
     "id": "lb",
     "maxclass": "newobj",
     "numinlets": 2,
     "numoutlets": 1,
     "outlettype": [
      "bang"
     ],
     "patching_rect": [
      20,
      40,
      300,
      22
     ],
     "text": "loadbang"
    }
   },
   {
    "box": {
     "id": "rm",
     "maxclass": "newobj",
     "numinlets": 2,
     "numoutlets": 2,
     "outlettype": [
      "",
      ""
     ],
     "patching_rect": [
      350,
      40,
      300,
      22
     ],
     "text": "ossia.remote threads_stream @deferset 1"
    }
   },
   {
    "box": {
     "id": "rn",
     "maxclass": "newobj",
     "numinlets": 2,
     "numoutlets": 1,
     "outlettype": [
      "int"
     ],
     "patching_rect": [
      20,
      70,
      300,
      22
     ],
     "text": "random 100"
    }
   },
   {
    "box": {
     "id": "pl",
     "maxclass": "newobj",
     "numinlets": 2,
     "numoutlets": 1,
     "outlettype": [
      "int"
     ],
     "patching_rect": [
      350,
      70,
      300,
      22
     ],
     "text": "+ 150"
    }
   },
   {
    "box": {
     "id": "dl",
     "maxclass": "newobj",
     "numinlets": 2,
     "numoutlets": 1,
     "outlettype": [
      "bang"
     ],
     "patching_rect": [
      20,
      100,
      300,
      22
     ],
     "text": "delay"
    }
   },
   {
    "box": {
     "id": "ds",
     "maxclass": "message",
     "numinlets": 2,
     "numoutlets": 1,
     "outlettype": [
      ""
     ],
     "patching_rect": [
      350,
      100,
      300,
      22
     ],
     "text": "dispose"
    }
   },
   {
    "box": {
     "id": "tp",
     "maxclass": "newobj",
     "numinlets": 2,
     "numoutlets": 2,
     "outlettype": [
      "",
      ""
     ],
     "patching_rect": [
      20,
      130,
      300,
      22
     ],
     "text": "thispatcher"
    }
   }
  ],
  "lines": [
   {
    "patchline": {
     "source": [
      "lb",
      0
     ],
     "destination": [
      "rn",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "rn",
      0
     ],
     "destination": [
      "pl",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "pl",
      0
     ],
     "destination": [
      "dl",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "dl",
      0
     ],
     "destination": [
      "ds",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "ds",
      0
     ],
     "destination": [
      "tp",
      0
     ]
    }
   }
  ]
 }
}