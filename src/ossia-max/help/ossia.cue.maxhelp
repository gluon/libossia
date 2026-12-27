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
			80.0,
			80.0,
			1000.0,
			760.0
		],
		"boxes": [
			{
				"box": {
					"id": "obj-1",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						20.0,
						15.0,
						940.0,
						21.0
					],
					"text": "ossia.cue",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"fontface": 1
				}
			},
			{
				"box": {
					"id": "obj-2",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						20.0,
						38.0,
						940.0,
						21.0
					],
					"text": "Keeps a list of cues, each one the values of the selected parameters of a device, and sends them back. The device of this patcher is on no network.",
					"fontname": "Lato Regular",
					"fontsize": 12.0
				}
			},
			{
				"box": {
					"id": "obj-3",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						20.0,
						75.0,
						420.0,
						21.0
					],
					"text": "The device: move the numbers",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"fontface": 1
				}
			},
			{
				"box": {
					"id": "obj-4",
					"maxclass": "newobj",
					"numinlets": 1,
					"numoutlets": 1,
					"patching_rect": [
						20.0,
						100.0,
						140.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "ossia.device cue_help"
				}
			},
			{
				"box": {
					"id": "obj-synth",
					"maxclass": "newobj",
					"numinlets": 0,
					"numoutlets": 0,
					"patching_rect": [
						180.0,
						100.0,
						55.0,
						22.0
					],
					"text": "p synth",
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
							200.0,
							200.0,
							420.0,
							260.0
						],
						"boxes": [
							{
								"box": {
									"id": "obj-1",
									"maxclass": "comment",
									"numinlets": 1,
									"numoutlets": 0,
									"patching_rect": [
										20.0,
										15.0,
										380.0,
										21.0
									],
									"text": "Two parameters under an ossia.model: /synth/gain and /synth/cutoff",
									"fontname": "Lato Regular",
									"fontsize": 12.0
								}
							},
							{
								"box": {
									"id": "obj-2",
									"maxclass": "newobj",
									"numinlets": 1,
									"numoutlets": 1,
									"patching_rect": [
										20.0,
										45.0,
										105.0,
										22.0
									],
									"outlettype": [
										""
									],
									"text": "ossia.model synth"
								}
							},
							{
								"box": {
									"id": "obj-3",
									"maxclass": "flonum",
									"numinlets": 1,
									"numoutlets": 2,
									"patching_rect": [
										20.0,
										85.0,
										60.0,
										22.0
									],
									"outlettype": [
										"",
										"bang"
									],
									"format": 6,
									"parameter_enable": 0
								}
							},
							{
								"box": {
									"id": "obj-4",
									"maxclass": "newobj",
									"numinlets": 1,
									"numoutlets": 2,
									"patching_rect": [
										20.0,
										115.0,
										380.0,
										22.0
									],
									"outlettype": [
										"",
										""
									],
									"text": "ossia.parameter gain @type float @range -60. 6. @default -12."
								}
							},
							{
								"box": {
									"id": "obj-5",
									"maxclass": "flonum",
									"numinlets": 1,
									"numoutlets": 2,
									"patching_rect": [
										20.0,
										165.0,
										60.0,
										22.0
									],
									"outlettype": [
										"",
										"bang"
									],
									"format": 6,
									"parameter_enable": 0
								}
							},
							{
								"box": {
									"id": "obj-6",
									"maxclass": "newobj",
									"numinlets": 1,
									"numoutlets": 2,
									"patching_rect": [
										20.0,
										195.0,
										380.0,
										22.0
									],
									"outlettype": [
										"",
										""
									],
									"text": "ossia.parameter cutoff @type float @range 20. 20000. @default 440."
								}
							}
						],
						"lines": [
							{
								"patchline": {
									"destination": [
										"obj-4",
										0
									],
									"source": [
										"obj-3",
										0
									]
								}
							},
							{
								"patchline": {
									"destination": [
										"obj-6",
										0
									],
									"source": [
										"obj-5",
										0
									]
								}
							}
						],
						"autosave": 0
					}
				}
			},
			{
				"box": {
					"id": "obj-5",
					"maxclass": "flonum",
					"numinlets": 1,
					"numoutlets": 2,
					"patching_rect": [
						20.0,
						135.0,
						60.0,
						22.0
					],
					"outlettype": [
						"",
						"bang"
					],
					"format": 6,
					"parameter_enable": 0
				}
			},
			{
				"box": {
					"id": "obj-6",
					"maxclass": "newobj",
					"numinlets": 1,
					"numoutlets": 2,
					"patching_rect": [
						20.0,
						165.0,
						222.0,
						22.0
					],
					"outlettype": [
						"",
						""
					],
					"text": "ossia.parameter level @range 0. 1."
				}
			},
			{
				"box": {
					"id": "obj-7",
					"maxclass": "flonum",
					"numinlets": 1,
					"numoutlets": 2,
					"patching_rect": [
						20.0,
						195.0,
						60.0,
						22.0
					],
					"outlettype": [
						"",
						"bang"
					],
					"format": 6,
					"parameter_enable": 0
				}
			},
			{
				"box": {
					"id": "obj-8",
					"maxclass": "flonum",
					"numinlets": 1,
					"numoutlets": 2,
					"patching_rect": [
						250.0,
						135.0,
						60.0,
						22.0
					],
					"outlettype": [
						"",
						"bang"
					],
					"format": 6,
					"parameter_enable": 0
				}
			},
			{
				"box": {
					"id": "obj-9",
					"maxclass": "newobj",
					"numinlets": 1,
					"numoutlets": 2,
					"patching_rect": [
						250.0,
						165.0,
						222.0,
						22.0
					],
					"outlettype": [
						"",
						""
					],
					"text": "ossia.parameter pan @range 0. 1."
				}
			},
			{
				"box": {
					"id": "obj-10",
					"maxclass": "flonum",
					"numinlets": 1,
					"numoutlets": 2,
					"patching_rect": [
						250.0,
						195.0,
						60.0,
						22.0
					],
					"outlettype": [
						"",
						"bang"
					],
					"format": 6,
					"parameter_enable": 0
				}
			},
			{
				"box": {
					"id": "obj-11",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						20.0,
						235.0,
						420.0,
						21.0
					],
					"text": "1. Make a cue, move the numbers, make another, recall",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"fontface": 1
				}
			},
			{
				"box": {
					"id": "obj-12",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						20.0,
						260.0,
						70.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "new verse"
				}
			},
			{
				"box": {
					"id": "obj-13",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						100.0,
						260.0,
						80.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "new chorus"
				}
			},
			{
				"box": {
					"id": "obj-14",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						20.0,
						290.0,
						85.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "recall verse"
				}
			},
			{
				"box": {
					"id": "obj-15",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						115.0,
						290.0,
						95.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "recall chorus"
				}
			},
			{
				"box": {
					"id": "obj-16",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						220.0,
						290.0,
						60.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "recall 0"
				}
			},
			{
				"box": {
					"id": "obj-17",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						20.0,
						320.0,
						105.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "recall/previous"
				}
			},
			{
				"box": {
					"id": "obj-18",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						135.0,
						320.0,
						80.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "recall/next"
				}
			},
			{
				"box": {
					"id": "obj-19",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						20.0,
						350.0,
						85.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "update verse"
				}
			},
			{
				"box": {
					"id": "obj-20",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						115.0,
						350.0,
						95.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "remove chorus"
				}
			},
			{
				"box": {
					"id": "obj-21",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						220.0,
						350.0,
						50.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "names"
				}
			},
			{
				"box": {
					"id": "obj-22",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						190.0,
						262.0,
						270.0,
						21.0
					],
					"text": "by default, the values of the whole device",
					"fontname": "Lato Regular",
					"fontsize": 12.0
				}
			},
			{
				"box": {
					"id": "obj-23",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						290.0,
						292.0,
						170.0,
						21.0
					],
					"text": "by rank, from 0: Init",
					"fontname": "Lato Regular",
					"fontsize": 12.0
				}
			},
			{
				"box": {
					"id": "obj-24",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						280.0,
						352.0,
						180.0,
						21.0
					],
					"text": "replies in the Max console",
					"fontname": "Lato Regular",
					"fontsize": 12.0
				}
			},
			{
				"box": {
					"id": "obj-25",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						20.0,
						390.0,
						440.0,
						21.0
					],
					"text": "2. Look at what a cue holds, write the list, read it",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"fontface": 1
				}
			},
			{
				"box": {
					"id": "obj-26",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						20.0,
						415.0,
						90.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "output verse"
				}
			},
			{
				"box": {
					"id": "obj-27",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						120.0,
						415.0,
						135.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "output verse /synth"
				}
			},
			{
				"box": {
					"id": "obj-28",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						20.0,
						445.0,
						45.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "write"
				}
			},
			{
				"box": {
					"id": "obj-29",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						75.0,
						445.0,
						45.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "read"
				}
			},
			{
				"box": {
					"id": "obj-30",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						130.0,
						445.0,
						45.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "json"
				}
			},
			{
				"box": {
					"id": "obj-31",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						265.0,
						417.0,
						200.0,
						21.0
					],
					"text": "nothing is sent to the device",
					"fontname": "Lato Regular",
					"fontsize": 12.0
				}
			},
			{
				"box": {
					"id": "obj-32",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						185.0,
						447.0,
						270.0,
						21.0
					],
					"text": "without a name, asks for the file",
					"fontname": "Lato Regular",
					"fontsize": 12.0
				}
			},
			{
				"box": {
					"id": "obj-33",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						490.0,
						75.0,
						480.0,
						21.0
					],
					"text": "3. Choose what the next new or update stores",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"fontface": 1
				}
			},
			{
				"box": {
					"id": "obj-34",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						490.0,
						100.0,
						160.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "selection/remove /synth"
				}
			},
			{
				"box": {
					"id": "obj-35",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						660.0,
						100.0,
						140.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "selection/add /synth"
				}
			},
			{
				"box": {
					"id": "obj-36",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						810.0,
						100.0,
						160.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "selection/switch /level"
				}
			},
			{
				"box": {
					"id": "obj-37",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						490.0,
						130.0,
						100.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "selection/dump"
				}
			},
			{
				"box": {
					"id": "obj-38",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						600.0,
						130.0,
						320.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "selection/filter_all @valuetype float @access bi"
				}
			},
			{
				"box": {
					"id": "obj-39",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						490.0,
						157.0,
						480.0,
						36.0
					],
					"text": "Changing the selection changes no cue: send new or update after it. Recalling a cue makes its parameters the selection.",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"linecount": 2
				}
			},
			{
				"box": {
					"id": "obj-40",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						490.0,
						205.0,
						480.0,
						21.0
					],
					"text": "4. The tree, for two jit.cellblock: the models, the parameters of one",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"fontface": 1
				}
			},
			{
				"box": {
					"id": "obj-41",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						490.0,
						230.0,
						65.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "explore /"
				}
			},
			{
				"box": {
					"id": "obj-42",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						565.0,
						230.0,
						140.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "display_model /synth"
				}
			},
			{
				"box": {
					"id": "obj-43",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						715.0,
						232.0,
						250.0,
						21.0
					],
					"text": "blue: in the selection",
					"fontname": "Lato Regular",
					"fontsize": 12.0
				}
			},
			{
				"box": {
					"id": "obj-44",
					"maxclass": "newobj",
					"numinlets": 1,
					"numoutlets": 2,
					"patching_rect": [
						20.0,
						500.0,
						65.0,
						22.0
					],
					"outlettype": [
						"",
						""
					],
					"text": "ossia.cue"
				}
			},
			{
				"box": {
					"id": "obj-45",
					"maxclass": "newobj",
					"numinlets": 4,
					"numoutlets": 4,
					"patching_rect": [
						20.0,
						540.0,
						195.0,
						22.0
					],
					"outlettype": [
						"",
						"",
						"",
						""
					],
					"text": "route models parameters size"
				}
			},
			{
				"box": {
					"id": "obj-46",
					"maxclass": "newobj",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						230.0,
						580.0,
						85.0,
						22.0
					],
					"text": "print output"
				}
			},
			{
				"box": {
					"id": "obj-47",
					"maxclass": "newobj",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						330.0,
						540.0,
						70.0,
						22.0
					],
					"text": "print cue"
				}
			},
			{
				"box": {
					"id": "obj-48",
					"maxclass": "jit.cellblock",
					"numinlets": 2,
					"numoutlets": 4,
					"patching_rect": [
						490.0,
						270.0,
						235.0,
						130.0
					],
					"outlettype": [
						"list",
						"",
						"",
						""
					],
					"cols": 1,
					"colwidth": 230,
					"rows": 1,
					"selmode": 0,
					"fontname": "Arial",
					"fontsize": 12.0
				}
			},
			{
				"box": {
					"id": "obj-49",
					"maxclass": "jit.cellblock",
					"numinlets": 2,
					"numoutlets": 4,
					"patching_rect": [
						735.0,
						270.0,
						235.0,
						130.0
					],
					"outlettype": [
						"list",
						"",
						"",
						""
					],
					"cols": 1,
					"colwidth": 230,
					"rows": 1,
					"selmode": 0,
					"fontname": "Arial",
					"fontsize": 12.0
				}
			},
			{
				"box": {
					"id": "obj-50",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						100.0,
						502.0,
						380.0,
						21.0
					],
					"text": "left: values and lists; right: replies. Some cords are hidden.",
					"fontname": "Lato Regular",
					"fontsize": 12.0
				}
			},
			{
				"box": {
					"id": "obj-51",
					"maxclass": "newobj",
					"numinlets": 1,
					"numoutlets": 1,
					"patching_rect": [
						490.0,
						440.0,
						60.0,
						22.0
					],
					"outlettype": [
						"bang"
					],
					"text": "loadbang"
				}
			},
			{
				"box": {
					"id": "obj-52",
					"maxclass": "newobj",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						490.0,
						470.0,
						65.0,
						22.0
					],
					"outlettype": [
						"bang"
					],
					"text": "delay 500"
				}
			},
			{
				"box": {
					"id": "obj-53",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						490.0,
						500.0,
						85.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "update Init"
				}
			},
			{
				"box": {
					"id": "obj-54",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						570.0,
						440.0,
						400.0,
						36.0
					],
					"text": "The list starts with one cue, Init, that holds nothing. This stores the values of the opening in it.",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"linecount": 2
				}
			},
			{
				"box": {
					"id": "obj-55",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						490.0,
						540.0,
						480.0,
						21.0
					],
					"text": "Before you recall",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"fontface": 1
				}
			},
			{
				"box": {
					"id": "obj-56",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						490.0,
						563.0,
						480.0,
						96.0
					],
					"text": "Known limit: after the recall of a cue that holds nothing (Init before its update, a name that does not exist), or after selection/remove /, Max freezes as soon as a parameter is created in the device. Recall a cue that holds values, or send selection/add /, before adding an object. Here Init is filled when the patcher opens.",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"linecount": 6
				}
			}
		],
		"lines": [
			{
				"patchline": {
					"destination": [
						"obj-6",
						0
					],
					"source": [
						"obj-5",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-7",
						0
					],
					"source": [
						"obj-6",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-9",
						0
					],
					"source": [
						"obj-8",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-10",
						0
					],
					"source": [
						"obj-9",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-12",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-13",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-14",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-15",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-16",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-17",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-18",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-19",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-20",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-21",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-26",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-27",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-28",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-29",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-30",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-34",
						0
					],
					"hidden": 1
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-35",
						0
					],
					"hidden": 1
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-36",
						0
					],
					"hidden": 1
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-37",
						0
					],
					"hidden": 1
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-38",
						0
					],
					"hidden": 1
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-41",
						0
					],
					"hidden": 1
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-42",
						0
					],
					"hidden": 1
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-45",
						0
					],
					"source": [
						"obj-44",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-47",
						0
					],
					"source": [
						"obj-44",
						1
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-48",
						0
					],
					"source": [
						"obj-45",
						0
					],
					"hidden": 1
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-49",
						0
					],
					"source": [
						"obj-45",
						1
					],
					"hidden": 1
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-46",
						0
					],
					"source": [
						"obj-45",
						3
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-52",
						0
					],
					"source": [
						"obj-51",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-53",
						0
					],
					"source": [
						"obj-52",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-44",
						0
					],
					"source": [
						"obj-53",
						0
					],
					"hidden": 1
				}
			}
		],
		"autosave": 0
	}
}
