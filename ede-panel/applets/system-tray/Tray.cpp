#include <FL/Fl.H>
#include <edelib/Debug.h>

#include "Panel.h"
#include "Tray.h"
#include "StatusNotifier.h"

/* space between icons */
#define TRAY_ICONS_SPACE 5

Tray::Tray() : Fl_Group(0, 0, 1, 25) {
	box(FL_FLAT_BOX);
	end();

	/* icons of applications that use the D-Bus StatusNotifierItem protocol */
	status_notifier_start(this);
}

Tray::~Tray() {
	status_notifier_stop();
}

void Tray::distribute_children(void) {
	int X = x(), Y = y();

	for(int i = 0; i < children(); i++) {
		child(i)->position(X, Y);
		X += child(i)->w() + TRAY_ICONS_SPACE;
	}
}

void Tray::add_to_tray(Fl_Widget *win) {
	insert(*win, 0);
	w(w() + win->w() + TRAY_ICONS_SPACE);

	distribute_children();

	EDE_PANEL_GET_PANEL_OBJECT(this)->relayout();
	EDE_PANEL_GET_PANEL_OBJECT(this)->redraw();
}

void Tray::remove_from_tray(Fl_Widget *win) {
	remove(win);
	w(w() - win->w() - TRAY_ICONS_SPACE);

	win->hide();
	delete win;

	distribute_children();

	EDE_PANEL_GET_PANEL_OBJECT(this)->relayout();
	EDE_PANEL_GET_PANEL_OBJECT(this)->redraw();
}

EDE_PANEL_APPLET_EXPORT (
 Tray,
 EDE_PANEL_APPLET_OPTION_ALIGN_RIGHT,
 "System Tray",
 "0.1",
 "empty",
 "Sanel Zukan, Vedran Ljubovic"
)
