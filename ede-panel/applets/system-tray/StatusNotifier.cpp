/*
 * StatusNotifierItem support for the EDE system tray
 * Copyright (C) 2026 EDE Authors
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

/*
 * Current applications put their tray icons on D-Bus (the StatusNotifierItem protocol used by
 * KDE, libappindicator/Ayatana and Qt) instead of the old XEmbed tray, which also cannot work
 * for native Wayland clients. This file implements both sides inside the tray applet:
 *
 *  - the watcher (org.kde.StatusNotifierWatcher), with which applications register their
 *    items; if another program already provides it, that one is used instead;
 *  - the host, which reads each item (icon, tooltip, menu) and shows it as a button: left
 *    click calls Activate, middle click SecondaryActivate, right click shows the item menu
 *    (com.canonical.dbusmenu) or calls ContextMenu.
 *
 * Two connections are used because an edelib connection with a registered object only receives
 * signals for that object, while the host needs signals from every item.
 */

#ifdef HAVE_CONFIG_H
# include <config.h>
#endif

#include "StatusNotifier.h"
/* defines EDELIB_HAVE_DBUS */
#include <edelib/edelib-global.h>

#ifdef EDELIB_HAVE_DBUS

#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include <list>
#include <memory>

#include <FL/Fl.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Menu_Item.H>
#include <FL/Fl_RGB_Image.H>
#include <FL/Fl_Shared_Image.H>

#include <edelib/Debug.h>
#include <edelib/IconLoader.h>
#include <edelib/EdbusConnection.h>
#include <edelib/EdbusMessage.h>
#include <edelib/EdbusData.h>
#include <edelib/EdbusList.h>
#include <edelib/EdbusDict.h>
#include <edelib/EdbusObjectPath.h>

#include "Tray.h"

EDELIB_NS_USING(IconLoader)
EDELIB_NS_USING(ICON_SIZE_SMALL)
EDELIB_NS_USING(EdbusConnection)
EDELIB_NS_USING(EdbusMessage)
EDELIB_NS_USING(EdbusData)
EDELIB_NS_USING(EdbusList)
EDELIB_NS_USING(EdbusDict)
EDELIB_NS_USING(EdbusVariant)
EDELIB_NS_USING(EdbusObjectPath)
EDELIB_NS_USING(EDBUS_SESSION)

#define WATCHER_NAME   "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH   "/StatusNotifierWatcher"
#define WATCHER_IFACE  "org.kde.StatusNotifierWatcher"
#define ITEM_IFACE     "org.kde.StatusNotifierItem"
#define ITEM_PATH      "/StatusNotifierItem"
#define DBUSMENU_IFACE "com.canonical.dbusmenu"
#define PROPS_IFACE    "org.freedesktop.DBus.Properties"

#define ICON_SIZE      22
#define CALL_TIMEOUT   500

static const char *watcher_introspect_xml =
"<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
" \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
"<node>\n"
" <interface name=\"org.kde.StatusNotifierWatcher\">\n"
"  <method name=\"RegisterStatusNotifierItem\"><arg name=\"service\" type=\"s\" direction=\"in\"/></method>\n"
"  <method name=\"RegisterStatusNotifierHost\"><arg name=\"service\" type=\"s\" direction=\"in\"/></method>\n"
"  <property name=\"RegisteredStatusNotifierItems\" type=\"as\" access=\"read\"/>\n"
"  <property name=\"IsStatusNotifierHostRegistered\" type=\"b\" access=\"read\"/>\n"
"  <property name=\"ProtocolVersion\" type=\"i\" access=\"read\"/>\n"
"  <signal name=\"StatusNotifierItemRegistered\"><arg type=\"s\"/></signal>\n"
"  <signal name=\"StatusNotifierItemUnregistered\"><arg type=\"s\"/></signal>\n"
"  <signal name=\"StatusNotifierHostRegistered\"/>\n"
" </interface>\n"
" <interface name=\"org.freedesktop.DBus.Properties\">\n"
"  <method name=\"Get\"><arg type=\"s\" direction=\"in\"/><arg type=\"s\" direction=\"in\"/><arg type=\"v\" direction=\"out\"/></method>\n"
"  <method name=\"GetAll\"><arg type=\"s\" direction=\"in\"/><arg type=\"a{sv}\" direction=\"out\"/></method>\n"
" </interface>\n"
" <interface name=\"org.freedesktop.DBus.Introspectable\">\n"
"  <method name=\"Introspect\"><arg type=\"s\" direction=\"out\"/></method>\n"
" </interface>\n"
"</node>\n";

static bool str_eq(const char *a, const char *b) {
	return a && b && strcmp(a, b) == 0;
}

/* ---------------------------------------------------------------- host: one button per item */

class SniItem;

struct SniState {
	Tray *tray;
	EdbusConnection watcher;     /* owns org.kde.StatusNotifierWatcher (when we provide it) */
	EdbusConnection host;        /* talks to the items and receives their signals */
	bool own_watcher;
	std::list<std::string> registered; /* "busname/path" of each item, as the watcher reports them */
	std::list<SniItem*> items;
};

static SniState *state = NULL;

static void item_menu(SniItem *item);

class SniItem : public Fl_Button {
public:
	std::string id, bus, owner, path, menu_path, tip; /* owner: unique bus name of 'bus' */
	bool item_is_menu;
	std::unique_ptr<Fl_Image> owned_icon; /* icon built from IconPixmap */

	SniItem(const std::string &i, const std::string &b, const std::string &p)
		: Fl_Button(0, 0, ICON_SIZE + 2, 25), id(i), bus(b), path(p), item_is_menu(false)
	{
		box(FL_FLAT_BOX);
		down_box(FL_FLAT_BOX);
		clear_visible_focus();
	}

	~SniItem() {
		image(NULL);
	}

	void call(const char *method, bool with_coords) {
		EdbusMessage msg;
		msg.create_method_call(bus.c_str(), path.c_str(), ITEM_IFACE, method);
		if(with_coords)
			msg << EdbusData::from_int32(Fl::event_x_root()) << EdbusData::from_int32(Fl::event_y_root());
		state->host.send(msg);
	}

	int handle(int e) {
		switch(e) {
			case FL_PUSH:
				return 1;
			case FL_RELEASE:
				if(!Fl::event_inside(this)) return 1;

				if(Fl::event_button() == FL_LEFT_MOUSE && !item_is_menu)
					call("Activate", true);
				else if(Fl::event_button() == FL_MIDDLE_MOUSE)
					call("SecondaryActivate", true);
				else
					item_menu(this);
				return 1;
		}

		return Fl_Button::handle(e);
	}
};

/* pick the IconPixmap closest to the tray size and convert ARGB32 (network order) to RGBA */
static Fl_Image *image_from_pixmaps(const EdbusData &data) {
	if(!data.is_array()) return NULL;

	EdbusList arr = data.to_array();
	EdbusList best_bytes = EdbusList::create_array();
	int best_w = 0, best_h = 0, best_diff = 1 << 30;

	for(EdbusList::const_iterator it = arr.begin(), ite = arr.end(); it != ite; ++it) {
		if(!it->is_struct()) continue;

		EdbusList st = it->to_struct();
		if(st.size() != 3) continue;

		EdbusList::const_iterator f = st.begin();
		if(!f->is_int32()) continue;
		int w = f->to_int32(); ++f;
		if(!f->is_int32()) continue;
		int h = f->to_int32(); ++f;
		if(!f->is_array() || w <= 0 || h <= 0) continue;

		int diff = w > ICON_SIZE ? w - ICON_SIZE : ICON_SIZE - w;
		if(diff < best_diff) {
			best_diff = diff;
			best_w = w;
			best_h = h;
			best_bytes = f->to_array();
		}
	}

	if(!best_w || (int)best_bytes.size() != best_w * best_h * 4)
		return NULL;

	unsigned char *rgba = new unsigned char[best_w * best_h * 4];
	unsigned char argb[4];
	int n = 0, k = 0;

	for(EdbusList::const_iterator it = best_bytes.begin(), ite = best_bytes.end(); it != ite; ++it) {
		argb[k++] = it->is_byte() ? it->to_byte() : 0;
		if(k == 4) {
			rgba[n++] = argb[1];
			rgba[n++] = argb[2];
			rgba[n++] = argb[3];
			rgba[n++] = argb[0];
			k = 0;
		}
	}

	Fl_RGB_Image *img = new Fl_RGB_Image(rgba, best_w, best_h, 4);
	img->alloc_array = 1;

	if(best_w == ICON_SIZE && best_h == ICON_SIZE)
		return img;

	Fl_Image *scaled = img->copy(ICON_SIZE, ICON_SIZE);
	delete img;
	return scaled;
}

/* read the item properties and update its button */
static void item_refresh(SniItem *item) {
	EdbusMessage msg, reply;
	msg.create_method_call(item->bus.c_str(), item->path.c_str(), PROPS_IFACE, "GetAll");
	msg << EdbusData::from_string(ITEM_IFACE);

	if(!state->host.send_with_reply_and_block(msg, CALL_TIMEOUT, reply) || reply.size() != 1)
		return;

	EdbusMessage::const_iterator rit = reply.begin();
	if(!rit->is_dict()) return;

	EdbusDict props = rit->to_dict();
	std::string icon_name, theme_path, title, status;
	EdbusData pixmaps;

	for(EdbusDict::const_iterator it = props.begin(), ite = props.end(); it != ite; ++it) {
		if(!it->key.is_string() || !it->value.is_variant()) continue;

		const char *key = it->key.to_string();
		EdbusData v = it->value.to_variant().value;

		if(str_eq(key, "IconName") && v.is_string())
			icon_name = v.to_string();
		else if(str_eq(key, "IconThemePath") && v.is_string())
			theme_path = v.to_string();
		else if(str_eq(key, "IconPixmap"))
			pixmaps = v;
		else if(str_eq(key, "Title") && v.is_string())
			title = v.to_string();
		else if(str_eq(key, "Status") && v.is_string())
			status = v.to_string();
		else if(str_eq(key, "ItemIsMenu") && v.is_bool())
			item->item_is_menu = v.to_bool();
		else if(str_eq(key, "Menu") && v.is_object_path())
			item->menu_path = v.to_object_path().path();
		else if(str_eq(key, "ToolTip") && v.is_struct()) {
			/* (icon name, icon pixmaps, title, description) */
			EdbusList st = v.to_struct();
			EdbusList::const_iterator f = st.begin();
			for(int i = 0; f != st.end() && i < 2; ++i) ++f;
			if(f != st.end() && f->is_string() && f->to_string()[0])
				item->tip = f->to_string();
		}
	}

	if(item->tip.empty())
		item->tip = title;
	item->tooltip(item->tip.empty() ? NULL : item->tip.c_str());

	/* an item that does not want attention right now */
	if(status == "Passive") {
		item->hide();
		return;
	}
	item->show();

	Fl_Image *img = NULL;
	item->owned_icon.reset();

	if(!icon_name.empty()) {
		/* an absolute path, a file in the item's own theme path, or a name from the icon theme */
		if(icon_name[0] == '/')
			img = Fl_Shared_Image::get(icon_name.c_str(), ICON_SIZE, ICON_SIZE);
		if(!img && !theme_path.empty()) {
			std::string p = theme_path + "/" + icon_name + ".png";
			img = Fl_Shared_Image::get(p.c_str(), ICON_SIZE, ICON_SIZE);
		}
		if(!img && IconLoader::inited())
			img = IconLoader::get(icon_name.c_str(), ICON_SIZE_SMALL);
	}

	if(!img && pixmaps.is_array()) {
		item->owned_icon.reset(image_from_pixmaps(pixmaps));
		img = item->owned_icon.get();
	}

	item->image(img);
	item->label(img ? NULL : "?");
	item->redraw();
}

/* "busname/path", ":1.5", "org.kde.StatusNotifierItem-123-1" or a path plus the sender */
static void split_service(const char *service, const char *sender, std::string &bus, std::string &path) {
	if(service[0] == '/') {
		bus = sender ? sender : "";
		path = service;
		return;
	}

	const char *slash = strchr(service, '/');
	if(slash) {
		bus.assign(service, slash - service);
		path = slash;
	} else {
		bus = service;
		path = ITEM_PATH;
	}
}

static SniItem *find_item_by_bus(const char *bus) {
	for(std::list<SniItem*>::iterator it = state->items.begin(); it != state->items.end(); ++it)
		if((*it)->bus == bus || (*it)->owner == bus) return *it;
	return NULL;
}

static void host_add_item(const std::string &id) {
	for(std::list<SniItem*>::iterator it = state->items.begin(); it != state->items.end(); ++it)
		if((*it)->id == id) return;

	std::string bus, path;
	split_service(id.c_str(), NULL, bus, path);

	SniItem *item = new SniItem(id, bus, path);
	state->items.push_back(item);

	/* signals come from the unique name, while items often register a well-known one */
	item->owner = bus;
	if(bus[0] != ':') {
		EdbusMessage msg, reply;
		msg.create_method_call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetNameOwner");
		msg << EdbusData::from_string(bus.c_str());
		if(state->host.send_with_reply_and_block(msg, CALL_TIMEOUT, reply) && reply.size() == 1 && reply.begin()->is_string())
			item->owner = reply.begin()->to_string();
	}

	/* the item tells us when its icon, tooltip or status change */
	const char *sigs[] = { "NewIcon", "NewToolTip", "NewStatus", "NewTitle", 0 };
	for(int i = 0; sigs[i]; i++)
		state->host.add_signal_match(item->path.c_str(), ITEM_IFACE, sigs[i]);

	item_refresh(item);
	state->tray->add_to_tray(item);
}

static void host_remove_item(const std::string &id) {
	for(std::list<SniItem*>::iterator it = state->items.begin(); it != state->items.end(); ++it) {
		if((*it)->id == id) {
			SniItem *item = *it;
			state->items.erase(it);
			/* remove_from_tray() deletes the widget */
			state->tray->remove_from_tray(item);
			return;
		}
	}
}

/* ---------------------------------------------------------------- item menus (com.canonical.dbusmenu) */

struct MenuEntry {
	int id;
	std::string label;
	bool enabled, separator, submenu_start, toggle, checked;
};

/* flatten the layout (ia{sv}av) into FLTK menu order, opening and closing submenus */
static void collect_menu(const EdbusData &node, std::vector<MenuEntry> &out, bool is_root) {
	if(!node.is_struct()) return;

	/* (id, properties, children); be lenient and accept a missing children array */
	EdbusList st = node.to_struct();
	if(st.size() < 2) return;

	EdbusList::const_iterator f = st.begin();
	int id = f->is_int32() ? f->to_int32() : 0; ++f;

	MenuEntry e = { id, "", true, false, false, false, false };
	bool visible = true, has_children = false;

	if(f->is_dict()) {
		EdbusDict props = f->to_dict();
		for(EdbusDict::const_iterator it = props.begin(); it != props.end(); ++it) {
			if(!it->key.is_string() || !it->value.is_variant()) continue;
			const char *key = it->key.to_string();
			EdbusData v = it->value.to_variant().value;

			if(str_eq(key, "label") && v.is_string()) {
				/* dbusmenu marks mnemonics with '_', FLTK with '&' */
				for(const char *p = v.to_string(); *p; p++) {
					if(*p == '_' && p[1] == '_') { e.label += '_'; p++; }
					else if(*p == '_') e.label += '&';
					else if(*p == '&') e.label += "&&";
					else if(*p == '/') e.label += "\\/";
					else e.label += *p;
				}
			}
			else if(str_eq(key, "enabled") && v.is_bool()) e.enabled = v.to_bool();
			else if(str_eq(key, "visible") && v.is_bool()) visible = v.to_bool();
			else if(str_eq(key, "type") && v.is_string()) e.separator = str_eq(v.to_string(), "separator");
			else if(str_eq(key, "toggle-type") && v.is_string()) e.toggle = v.to_string()[0] != '\0';
			else if(str_eq(key, "toggle-state") && v.is_int32()) e.checked = v.to_int32() == 1;
			else if(str_eq(key, "children-display") && v.is_string()) has_children = str_eq(v.to_string(), "submenu");
		}
	}
	++f;

	if(!visible) return;

	EdbusList children = (f != st.end() && f->is_array()) ? f->to_array() : EdbusList::create_array();
	has_children = has_children || children.size() > 0;

	if(!is_root) {
		e.submenu_start = has_children;
		out.push_back(e);
	}

	if(has_children || is_root) {
		for(EdbusList::const_iterator it = children.begin(); it != children.end(); ++it) {
			EdbusData child = it->is_variant() ? it->to_variant().value : *it;
			collect_menu(child, out, false);
		}

		if(!is_root) {
			MenuEntry end = { -1, "", true, false, false, false, false };
			out.push_back(end);
		}
	}
}

static void menu_event(SniItem *item, int id) {
	EdbusVariant data;
	data.value = EdbusData::from_int32(0);

	EdbusMessage msg;
	msg.create_method_call(item->bus.c_str(), item->menu_path.c_str(), DBUSMENU_IFACE, "Event");
	msg << EdbusData::from_int32(id) << EdbusData::from_string("clicked")
		<< EdbusData::from_variant(data) << EdbusData::from_uint32(0);
	state->host.send(msg);
}

static bool show_dbusmenu(SniItem *item) {
	if(item->menu_path.empty() || item->menu_path == "/") return false;

	/* let the application update the menu before it is shown */
	EdbusMessage about;
	about.create_method_call(item->bus.c_str(), item->menu_path.c_str(), DBUSMENU_IFACE, "AboutToShow");
	about << EdbusData::from_int32(0);
	EdbusMessage ignored;
	state->host.send_with_reply_and_block(about, CALL_TIMEOUT, ignored);

	/* only the properties used here */
	EdbusList names = EdbusList::create_array();
	const char *wanted[] = { "type", "label", "enabled", "visible", "toggle-type", "toggle-state", "children-display", 0 };
	for(int i = 0; wanted[i]; i++)
		names << EdbusData::from_string(wanted[i]);

	EdbusMessage msg, reply;
	msg.create_method_call(item->bus.c_str(), item->menu_path.c_str(), DBUSMENU_IFACE, "GetLayout");
	msg << EdbusData::from_int32(0) << EdbusData::from_int32(-1) << EdbusData::from_array(names);

	if(!state->host.send_with_reply_and_block(msg, CALL_TIMEOUT, reply) || reply.size() != 2)
		return false;

	EdbusMessage::const_iterator it = reply.begin();
	++it; /* skip the revision */

	std::vector<MenuEntry> entries;
	collect_menu(*it, entries, true);
	if(entries.empty()) return false;

	/* FLTK menu: one item per entry, a NULL text item closes a submenu or the whole menu */
	std::vector<Fl_Menu_Item> menu(entries.size() + 1);
	memset(menu.data(), 0, sizeof(Fl_Menu_Item) * menu.size());

	size_t n = 0;
	for(size_t i = 0; i < entries.size(); i++) {
		MenuEntry &e = entries[i];

		if(e.id == -1) {
			n++; /* zeroed item ends the submenu */
			continue;
		}

		if(e.separator) {
			/* FLTK draws a separator under the previous item */
			if(n > 0) menu[n - 1].flags |= FL_MENU_DIVIDER;
			continue;
		}

		Fl_Menu_Item &m = menu[n++];
		m.text = entries[i].label.c_str();
		m.argument((long)e.id);
		if(!e.enabled) m.flags |= FL_MENU_INACTIVE;
		if(e.submenu_start) m.flags |= FL_SUBMENU;
		if(e.toggle) m.flags |= FL_MENU_TOGGLE | (e.checked ? FL_MENU_VALUE : 0);
	}

	if(n == 0) return false;

	const Fl_Menu_Item *picked = menu[0].popup(Fl::event_x(), Fl::event_y());
	if(picked && !(picked->flags & FL_SUBMENU))
		menu_event(item, (int)picked->argument());

	return true;
}

static void item_menu(SniItem *item) {
	if(!show_dbusmenu(item))
		item->call("ContextMenu", true);
}

/* ---------------------------------------------------------------- watcher */

static void watcher_signal(const char *member, const char *arg) {
	EdbusMessage sig;
	sig.create_signal(WATCHER_PATH, WATCHER_IFACE, member);
	if(arg) sig << EdbusData::from_string(arg);
	state->watcher.send(sig);
}

static EdbusData watcher_property(const char *name, bool &ok) {
	ok = true;

	if(str_eq(name, "IsStatusNotifierHostRegistered"))
		return EdbusData::from_bool(true);

	if(str_eq(name, "ProtocolVersion"))
		return EdbusData::from_int32(0);

	if(str_eq(name, "RegisteredStatusNotifierItems")) {
		/* typed, so the list can be sent even when it is empty */
		EdbusList arr = EdbusList::create_array(edelib::EDBUS_TYPE_STRING);
		for(std::list<std::string>::iterator it = state->registered.begin(); it != state->registered.end(); ++it)
			arr << EdbusData::from_string(it->c_str());
		return EdbusData::from_array(arr);
	}

	ok = false;
	return EdbusData::from_invalid();
}

/*
 * Items are added from the event loop, not from inside the D-Bus callback: the host asks the
 * item for its properties with a blocking call, and the item is itself still waiting for the
 * reply to RegisterStatusNotifierItem, which leaves only when the callback returns.
 */
static std::list<std::string> pending_items;

static void add_pending_items(void *) {
	while(state && !pending_items.empty()) {
		std::string id = pending_items.front();
		pending_items.pop_front();
		host_add_item(id);
	}
}

static void queue_item(const std::string &id) {
	pending_items.push_back(id);
	Fl::add_timeout(0.0, add_pending_items);
}

/* the same for refreshing an item after it signalled a change */
static std::list<std::string> pending_refresh;

static void refresh_pending_items(void *) {
	while(state && !pending_refresh.empty()) {
		std::string id = pending_refresh.front();
		pending_refresh.pop_front();

		for(std::list<SniItem*>::iterator it = state->items.begin(); it != state->items.end(); ++it) {
			if((*it)->id == id) {
				item_refresh(*it);
				state->tray->redraw();
				break;
			}
		}
	}
}

static void queue_refresh(const std::string &id) {
	pending_refresh.push_back(id);
	Fl::add_timeout(0.0, refresh_pending_items);
}

static void watcher_register(const std::string &id) {
	for(std::list<std::string>::iterator it = state->registered.begin(); it != state->registered.end(); ++it)
		if(*it == id) return;

	state->registered.push_back(id);
	watcher_signal("StatusNotifierItemRegistered", id.c_str());
	queue_item(id);
}

static void watcher_unregister_bus(const char *bus) {
	for(std::list<std::string>::iterator it = state->registered.begin(); it != state->registered.end(); ) {
		std::string b, p;
		split_service(it->c_str(), NULL, b, p);

		SniItem *item = find_item_by_bus(bus);
		if(b == bus || (item && item->id == *it)) {
			std::string id = *it;
			it = state->registered.erase(it);
			watcher_signal("StatusNotifierItemUnregistered", id.c_str());
			host_remove_item(id);
		} else {
			++it;
		}
	}
}

static int watcher_method_cb(const EdbusMessage *m, void *) {
	EdbusMessage reply;
	EdbusMessage::const_iterator it = m->begin();

	if(str_eq(m->member(), "RegisterStatusNotifierItem") && m->size() == 1 && it->is_string()) {
		std::string bus, path;
		split_service(it->to_string(), m->sender(), bus, path);

		reply.create_reply(*m);
		state->watcher.send(reply);

		watcher_register(bus + path);
		return 1;
	}

	if(str_eq(m->member(), "RegisterStatusNotifierHost")) {
		reply.create_reply(*m);
		state->watcher.send(reply);
		return 1;
	}

	if(str_eq(m->interface(), PROPS_IFACE) && str_eq(m->member(), "Get") && m->size() == 2) {
		++it;
		bool ok;
		EdbusData val = watcher_property(it->is_string() ? it->to_string() : "", ok);
		if(ok) {
			EdbusVariant v;
			v.value = val;
			reply.create_reply(*m);
			reply << EdbusData::from_variant(v);
		} else {
			reply.create_error_reply(*m, "No such property");
		}
		state->watcher.send(reply);
		return 1;
	}

	if(str_eq(m->interface(), PROPS_IFACE) && str_eq(m->member(), "GetAll")) {
		EdbusDict d;
		const char *names[] = { "IsStatusNotifierHostRegistered", "ProtocolVersion", "RegisteredStatusNotifierItems", 0 };
		for(int i = 0; names[i]; i++) {
			bool ok;
			EdbusData val = watcher_property(names[i], ok);
			if(!ok) continue;
			EdbusVariant v;
			v.value = val;
			d.append(EdbusData::from_string(names[i]), EdbusData::from_variant(v));
		}
		reply.create_reply(*m);
		reply << EdbusData::from_dict(d);
		state->watcher.send(reply);
		return 1;
	}

	if(str_eq(m->member(), "Introspect")) {
		reply.create_reply(*m);
		reply << EdbusData::from_string(watcher_introspect_xml);
		state->watcher.send(reply);
		return 1;
	}

	reply.create_error_reply(*m, "Unknown method");
	state->watcher.send(reply);
	return 1;
}

/* ---------------------------------------------------------------- host signals */

static int host_signal_cb(const EdbusMessage *m, void *) {
	/* a program left the bus: drop its items */
	if(str_eq(m->interface(), "org.freedesktop.DBus") && str_eq(m->member(), "NameOwnerChanged") && m->size() == 3) {
		EdbusMessage::const_iterator it = m->begin();
		const char *name = it->is_string() ? it->to_string() : "";
		++it; ++it;
		const char *new_owner = it->is_string() ? it->to_string() : "x";

		if(!new_owner[0]) {
			if(state->own_watcher)
				watcher_unregister_bus(name);
			else {
				SniItem *item;
				while((item = find_item_by_bus(name)) != NULL)
					host_remove_item(item->id);
			}
		}
		return 1;
	}

	/* an item changed its icon, tooltip, title or status */
	if(str_eq(m->interface(), ITEM_IFACE)) {
		const char *sender = m->sender() ? m->sender() : "";
		const char *path = m->path() ? m->path() : "";

		for(std::list<SniItem*>::iterator it = state->items.begin(); it != state->items.end(); ++it) {
			if((*it)->owner == sender && (*it)->path == path)
				queue_refresh((*it)->id);
		}
		return 1;
	}

	/* items from an external watcher */
	if(!state->own_watcher && str_eq(m->interface(), WATCHER_IFACE)) {
		EdbusMessage::const_iterator it = m->begin();
		if(m->size() == 1 && it->is_string()) {
			if(str_eq(m->member(), "StatusNotifierItemRegistered"))
				queue_item(it->to_string());
			else if(str_eq(m->member(), "StatusNotifierItemUnregistered"))
				host_remove_item(it->to_string());
		}
		return 1;
	}

	return 0;
}

/* another program is the watcher: register as host and load the items it already has */
static void use_external_watcher(void) {
	EdbusMessage msg, reply;
	msg.create_method_call(WATCHER_NAME, WATCHER_PATH, WATCHER_IFACE, "RegisterStatusNotifierHost");
	msg << EdbusData::from_string(state->host.unique_name());
	state->host.send_with_reply_and_block(msg, CALL_TIMEOUT, reply);

	state->host.add_signal_match(WATCHER_PATH, WATCHER_IFACE, "StatusNotifierItemRegistered");
	state->host.add_signal_match(WATCHER_PATH, WATCHER_IFACE, "StatusNotifierItemUnregistered");

	EdbusMessage get, items;
	get.create_method_call(WATCHER_NAME, WATCHER_PATH, PROPS_IFACE, "Get");
	get << EdbusData::from_string(WATCHER_IFACE) << EdbusData::from_string("RegisteredStatusNotifierItems");
	if(!state->host.send_with_reply_and_block(get, CALL_TIMEOUT, items) || items.size() != 1)
		return;

	EdbusMessage::const_iterator it = items.begin();
	if(!it->is_variant()) return;

	EdbusData v = it->to_variant().value;
	if(!v.is_array()) return;

	EdbusList arr = v.to_array();
	for(EdbusList::const_iterator a = arr.begin(); a != arr.end(); ++a)
		if(a->is_string()) host_add_item(a->to_string());
}

bool status_notifier_start(Tray *tray) {
	if(state) return true;

	state = new SniState;
	state->tray = tray;
	state->own_watcher = false;

	if(!state->host.connect(EDBUS_SESSION)) {
		delete state;
		state = NULL;
		return false;
	}

	state->host.add_signal_match("/org/freedesktop/DBus", "org.freedesktop.DBus", "NameOwnerChanged");
	state->host.signal_callback(host_signal_cb, NULL);
	state->host.setup_listener_with_fltk();

	if(state->watcher.connect(EDBUS_SESSION) && state->watcher.request_name(WATCHER_NAME)) {
		state->own_watcher = true;
		state->watcher.register_object(WATCHER_PATH);
		state->watcher.method_callback(watcher_method_cb, NULL);
		state->watcher.setup_listener_with_fltk();
		watcher_signal("StatusNotifierHostRegistered", NULL);
	} else {
		E_DEBUG(E_STRLOC ": another StatusNotifierWatcher is running, using it\n");
		use_external_watcher();
	}

	return true;
}

void status_notifier_stop(void) {
	if(!state) return;

	/* the tray deletes its children (the item buttons) itself */
	Fl::remove_timeout(add_pending_items);
	Fl::remove_timeout(refresh_pending_items);
	pending_items.clear();
	pending_refresh.clear();
	state->items.clear();
	delete state;
	state = NULL;
}

#else /* EDELIB_HAVE_DBUS */

bool status_notifier_start(Tray *) { return false; }
void status_notifier_stop(void) { }

#endif
