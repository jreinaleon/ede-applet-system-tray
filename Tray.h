#ifndef __TRAY_H__
#define __TRAY_H__

#include <FL/Fl_Group.H>
#include <edelib/edelib-global.h>
#include <edelib/Debug.h>
#include "Applet.h"

/*
 * Notification area: icons of applications using the D-Bus StatusNotifierItem protocol
 * (StatusNotifier.cpp), shown as FLTK widgets.
 */
class Tray : public Fl_Group {
private:
	void distribute_children(void);
public:
	Tray();
	~Tray();

	void add_to_tray(Fl_Widget *w);
	void remove_from_tray(Fl_Widget *w);
};

#endif
