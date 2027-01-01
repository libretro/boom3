/*
 * The link page, and the entry in the main menu that opens it.
 *
 * Both are this port's own: the page is a GUI of its own that no pak holds,
 * and the entry is one window put on top of the main menu once that has been
 * read from the paks (idUserInterfaceLocal::InitFromFile).  They draw with
 * plain fills and the menu font, and what they say is set by
 * idSessionLocal::LinkMenuGuiVars.
 */
#ifndef __LINKGUI_H__
#define __LINKGUI_H__

#define LINK_GUI_NAME "guis/link.gui"

static const char linkEntrySource[] =
	"LinkPlayEntry {\n"
	"	rect		196, 443, 168, 21\n"
	"	text		\"LINK PLAY\"\n"
	"	textscale	0.26\n"
	"	textalign	1\n"
	"	forecolor	1, 1, 1, 0.4\n"
	"	visible		( \"desktop::selected\" == 0 && \"desktop::doomme\" == 1 && \"gui::inGame\" == 0 )\n"
	"	onMouseEnter { set \"forecolor\" \"1 1 1 1\" ; }\n"
	"	onMouseExit { set \"forecolor\" \"1 1 1 0.4\" ; }\n"
	"	onAction { set \"cmd\" \"play guisounds_menuclickup ; linkMenu\" ; }\n"
	"}\n";

/* and in Quake 4's, in the place of "quit current game", which is not there
 * while this is */
static const char linkEntrySourceQ4[] =
	"LinkPlayEntry {\n"
	"	rect		0, 322, 413, 52\n"
	"	background	\"gfx/guis/mainmenu/b1_dark\"\n"
	"	matcolor	1, 1, 1, 0.4\n"
	"	noevents	1\n"
	"	visible		( \"desktop::curr\" == 0 && \"desktop::active\" == 0 && \"gui::inGame\" == 0 && \"desktop::video_check\" == 0 )\n"
	"	windowDef LinkPlayCorner {\n"
	"		rect		32, 19, 12, 12\n"
	"		background	\"gfx/guis/mainmenu/corner\"\n"
	"		matcolor	0.564, 0.603, 0.286, 0.4\n"
	"		noevents	1\n"
	"	}\n"
	"}\n"
	"LinkPlayButton {\n"
	"	rect		44, 334, 314, 23\n"
	"	text		\"LINK PLAY\"\n"
	"	textscale	0.33\n"
	"	font		\"fonts/marine\"\n"
	"	forecolor	1, 1, 1, 0.8\n"
	"	visible		( \"desktop::curr\" == 0 && \"desktop::active\" == 0 && \"gui::inGame\" == 0 && \"desktop::video_check\" == 0 )\n"
	"	onMouseEnter {\n"
	"		set \"forecolor\" \"0.89 0.537 0 1\" ;\n"
	"		set \"LinkPlayEntry::matcolor_w\" \"0.8\" ;\n"
	"		set \"textscale\" \"0.34\" ;\n"
	"		set \"cmd\" \"play main_menu_mouseover\" ;\n"
	"	}\n"
	"	onMouseExit {\n"
	"		set \"forecolor\" \"1 1 1 0.8\" ;\n"
	"		set \"LinkPlayEntry::matcolor_w\" \"0.4\" ;\n"
	"		set \"textscale\" \"0.33\" ;\n"
	"	}\n"
	"	onAction { set \"cmd\" \"play main_menu_selection ; linkMenu\" ; }\n"
	"}\n";

/* a line of the page: its name on the left, its value on the right, and a bar
 * behind the one that is chosen */
#define LINK_GUI_ROW( n, y ) \
	"	windowDef Row" #n " {\n" \
	"		rect		120, " #y ", 400, 24\n" \
	"		visible		( \"gui::link_row" #n "\" != 0 )\n" \
	"		onMouseEnter { set \"cmd\" \"linkPoint " #n "\" ; }\n" \
	"		onAction { set \"cmd\" \"linkPress " #n "\" ; }\n" \
	"		windowDef Row" #n "Bar {\n" \
	"			rect		0, 0, 400, 24\n" \
	"			backcolor	0.45, 0.55, 0.7, 0.45\n" \
	"			visible		( \"gui::link_sel\" == " #n " )\n" \
	"			noevents	1\n" \
	"		}\n" \
	"		windowDef Row" #n "Name {\n" \
	"			rect		12, 3, 376, 20\n" \
	"			text		\"gui::link_name" #n "\"\n" \
	"			textscale	0.25\n" \
	"			forecolor	0.6, 0.85, 1, 1\n" \
	"			noevents	1\n" \
	"		}\n" \
	"		windowDef Row" #n "Value {\n" \
	"			rect		180, 3, 208, 20\n" \
	"			text		\"gui::link_value" #n "\"\n" \
	"			textscale	0.25\n" \
	"			textalign	2\n" \
	"			forecolor	1, 1, 1, 1\n" \
	"			noevents	1\n" \
	"		}\n" \
	"	}\n"

static const char linkPageSource[] =
	"windowDef Desktop {\n"
	"	rect		0, 0, 640, 480\n"
	"	backcolor	0, 0, 0, 1\n"
	"	menugui		1\n"
	"	onESC { set \"cmd\" \"linkBack\" ; }\n"
	"	windowDef Sky {\n"
	"		rect		-200, 0, 1024, 1024\n"
	"		background	\"gui/mainmenu/star\"\n"
	"		matcolor	0.7, 0.7, 0.7, 0.7\n"
	"		matscalex	4\n"
	"		matscaley	4\n"
	"		noevents	1\n"
	"	}\n"
	"	windowDef Panel {\n"
	"		rect		100, 60, 440, 350\n"
	"		backcolor	0.05, 0.08, 0.11, 0.85\n"
	"		bordercolor	0.45, 0.55, 0.7, 0.5\n"
	"		bordersize	1\n"
	"		noevents	1\n"
	"	}\n"
	"	windowDef TitleBar {\n"
	"		rect		100, 60, 440, 30\n"
	"		backcolor	0.45, 0.55, 0.7, 0.3\n"
	"		noevents	1\n"
	"	}\n"
	"	windowDef Title {\n"
	"		rect		112, 65, 400, 24\n"
	"		text		\"LINK PLAY\"\n"
	"		textscale	0.32\n"
	"		forecolor	1, 1, 1, 1\n"
	"		noevents	1\n"
	"	}\n"
	/* a lamp: red with no cable, amber with nothing at its end, green */
	"	windowDef LampOff {\n"
	"		rect		124, 105, 12, 12\n"
	"		backcolor	0.75, 0.15, 0.1, 1\n"
	"		visible		( \"gui::link_state\" == 0 )\n"
	"		noevents	1\n"
	"	}\n"
	"	windowDef LampWait {\n"
	"		rect		124, 105, 12, 12\n"
	"		backcolor	0.9, 0.6, 0.1, 1\n"
	"		visible		( \"gui::link_state\" == 1 )\n"
	"		noevents	1\n"
	"	}\n"
	"	windowDef LampOn {\n"
	"		rect		124, 105, 12, 12\n"
	"		backcolor	0.2, 0.8, 0.25, 1\n"
	"		visible		( \"gui::link_state\" == 2 )\n"
	"		noevents	1\n"
	"	}\n"
	"	windowDef Status {\n"
	"		rect		146, 101, 380, 20\n"
	"		text		\"gui::link_status\"\n"
	"		textscale	0.26\n"
	"		forecolor	1, 1, 1, 1\n"
	"		noevents	1\n"
	"	}\n"
	"	windowDef Detail {\n"
	"		rect		146, 123, 380, 36\n"
	"		text		\"gui::link_detail\"\n"
	"		textscale	0.21\n"
	"		forecolor	0.7, 0.8, 0.9, 1\n"
	"		noevents	1\n"
	"	}\n"
	LINK_GUI_ROW( 0, 172 )
	LINK_GUI_ROW( 1, 200 )
	LINK_GUI_ROW( 2, 228 )
	LINK_GUI_ROW( 3, 256 )
	LINK_GUI_ROW( 4, 300 )
	LINK_GUI_ROW( 5, 328 )
	"	windowDef Hint {\n"
	"		rect		112, 372, 416, 32\n"
	"		text		\"gui::link_hint\"\n"
	"		textscale	0.2\n"
	"		textalign	1\n"
	"		forecolor	0.7, 0.8, 0.9, 1\n"
	"		noevents	1\n"
	"	}\n"
	"}\n";

#endif /* !__LINKGUI_H__ */
