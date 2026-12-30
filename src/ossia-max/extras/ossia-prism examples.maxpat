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
			368.0,
			158.0,
			790.0,
			520.0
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
						740.0,
						21.0
					],
					"text": "ossia-prism, Julien Bayle, PRISM (CNRS), https://www.prism.cnrs.fr/",
					"fontname": "Lato Regular",
					"fontsize": 12.0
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
						41.0,
						740.0,
						21.0
					],
					"text": "The examples of ossia-prism: click a message to open its patcher.",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"fontface": 1
				}
			},
			{
				"box": {
					"id": "obj-3",
					"maxclass": "newobj",
					"numinlets": 1,
					"numoutlets": 1,
					"patching_rect": [
						20.0,
						470.0,
						65.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "pcontrol"
				}
			},
			{
				"box": {
					"id": "obj-4",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						20.0,
						80.0,
						260.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "load ossia.panel.maxpat"
				}
			},
			{
				"box": {
					"id": "obj-5",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						290.0,
						74.0,
						480.0,
						36.0
					],
					"text": "ossia.panel: a page in a jweb with a control for each parameter of an ossia.device; @hold keeps your hand on a slider while the page writes.",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"linecount": 2
				}
			},
			{
				"box": {
					"id": "obj-6",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						20.0,
						134.0,
						260.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "load ossia.v8connector.demo.maxpat"
				}
			},
			{
				"box": {
					"id": "obj-7",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						290.0,
						128.0,
						480.0,
						36.0
					],
					"text": "ossia.v8connector: one tree with an ossia.parameter placed by hand and two v8ui, one that declares its parameters through the object, one that binds to them.",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"linecount": 2
				}
			},
			{
				"box": {
					"id": "obj-8",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						20.0,
						188.0,
						260.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "load ossia.v8connector.grid.maxpat"
				}
			},
			{
				"box": {
					"id": "obj-9",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						290.0,
						182.0,
						480.0,
						36.0
					],
					"text": "ossia.v8connector: a click on a cell of a v8ui grid declares a parameter, a second click removes it; a jweb shows the served OSCQuery tree live.",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"linecount": 2
				}
			},
			{
				"box": {
					"id": "obj-10",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						20.0,
						242.0,
						260.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "load ossia.v8connector.load.maxpat"
				}
			},
			{
				"box": {
					"id": "obj-11",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						290.0,
						236.0,
						480.0,
						36.0
					],
					"text": "ossia.v8connector: 3000 parameters set at each frame and followed by a client in the same Max, drawn as a cloud of points; compare @bundle 1 and 0.",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"linecount": 2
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
						296.0,
						260.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "load model_view_example.maxpat"
				}
			},
			{
				"box": {
					"id": "obj-13",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						290.0,
						290.0,
						480.0,
						36.0
					],
					"text": "ossia.model, ossia.view and ossia.remote: the parameters of nested models, reached by their addresses and from a view.",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"linecount": 2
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
						350.0,
						260.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "load pattern-matching_examples.maxpat"
				}
			},
			{
				"box": {
					"id": "obj-15",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						290.0,
						344.0,
						480.0,
						36.0
					],
					"text": "Patterns in addresses: an ossia.parameter that makes several nodes, an ossia.remote that follows every node that matches.",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"linecount": 2
				}
			},
			{
				"box": {
					"id": "obj-16",
					"maxclass": "message",
					"numinlets": 2,
					"numoutlets": 1,
					"patching_rect": [
						20.0,
						404.0,
						260.0,
						22.0
					],
					"outlettype": [
						""
					],
					"text": "load \"score client.maxpat\""
				}
			},
			{
				"box": {
					"id": "obj-17",
					"maxclass": "comment",
					"numinlets": 1,
					"numoutlets": 0,
					"patching_rect": [
						290.0,
						398.0,
						480.0,
						36.0
					],
					"text": "ossia.client: Max plays, stops and follows ossia score, which must run on this machine (OSCQuery, port 9999).",
					"fontname": "Lato Regular",
					"fontsize": 12.0,
					"linecount": 2
				}
			}
		],
		"lines": [
			{
				"patchline": {
					"destination": [
						"obj-3",
						0
					],
					"source": [
						"obj-4",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-3",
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
						"obj-3",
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
						"obj-3",
						0
					],
					"source": [
						"obj-10",
						0
					]
				}
			},
			{
				"patchline": {
					"destination": [
						"obj-3",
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
						"obj-3",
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
						"obj-3",
						0
					],
					"source": [
						"obj-16",
						0
					]
				}
			}
		],
		"autosave": 0,
		"showrootpatcherontab": 0,
		"showontab": 0
	}
}
