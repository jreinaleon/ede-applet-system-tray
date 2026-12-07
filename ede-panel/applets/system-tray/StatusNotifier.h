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

#ifndef __STATUSNOTIFIER_H__
#define __STATUSNOTIFIER_H__

class Tray;

/*
 * Start StatusNotifierItem support for the given tray: acts as org.kde.StatusNotifierWatcher
 * (or uses an existing one) and as the host that shows every registered item as an icon.
 * Returns false when D-Bus is not available; the XEmbed tray keeps working either way.
 */
bool status_notifier_start(Tray *tray);

/* stop it and remove the icons; called when the tray goes away */
void status_notifier_stop(void);

#endif
