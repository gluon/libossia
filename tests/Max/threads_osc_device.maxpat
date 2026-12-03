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
     "text": "tests/Max/check_threads.py osc: threads_osc counts at 1 kHz on 7433 and 7434 for 30 s, then closes"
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
     "id": "tb",
     "maxclass": "newobj",
     "numinlets": 2,
     "numoutlets": 2,
     "outlettype": [
      "bang",
      "bang"
     ],
     "patching_rect": [
      350,
      40,
      300,
      22
     ],
     "text": "t b b b"
    }
   },
   {
    "box": {
     "id": "ex",
     "maxclass": "message",
     "numinlets": 2,
     "numoutlets": 1,
     "outlettype": [
      ""
     ],
     "patching_rect": [
      20,
      70,
      300,
      22
     ],
     "text": "expose oscquery 7433 7434"
    }
   },
   {
    "box": {
     "id": "dv",
     "maxclass": "newobj",
     "numinlets": 2,
     "numoutlets": 1,
     "outlettype": [
      ""
     ],
     "patching_rect": [
      350,
      70,
      300,
      22
     ],
     "text": "ossia.device threads_osc"
    }
   },
   {
    "box": {
     "id": "mt",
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
     "text": "metro 1"
    }
   },
   {
    "box": {
     "id": "ct",
     "maxclass": "newobj",
     "numinlets": 2,
     "numoutlets": 4,
     "outlettype": [
      "int",
      "",
      "",
      "int"
     ],
     "patching_rect": [
      350,
      100,
      300,
      22
     ],
     "text": "counter"
    }
   },
   {
    "box": {
     "id": "pn",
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
     "text": "ossia.parameter n @type int"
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
      350,
      130,
      300,
      22
     ],
     "text": "delay 30000"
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
      20,
      160,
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
      350,
      160,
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
      "tb",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "tb",
      2
     ],
     "destination": [
      "ex",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "ex",
      0
     ],
     "destination": [
      "dv",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "tb",
      1
     ],
     "destination": [
      "mt",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "mt",
      0
     ],
     "destination": [
      "ct",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "ct",
      0
     ],
     "destination": [
      "pn",
      0
     ]
    }
   },
   {
    "patchline": {
     "source": [
      "tb",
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