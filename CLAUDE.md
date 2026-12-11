# ede-applet-system-tray

Bandeja StatusNotifierItem: watcher, host y menús dbusmenu.

Componente de EDE Desktop 3.0 (Wayland nativo sobre labwc, FLTK 1.4 parcheada, C++23).
Las normas comunes (directrices, lista de repositorios, orden de pruebas) están en el repo
`jreinaleon/ede`, carpeta `docs/`. Para trabajar en este componente basta con este fichero y
el código de este repo; consulta `docs/` solo si la tarea cruza componentes.

## Depende de

- ede-core (edelib y reglas CMake: find_package(ede-core 3.0))
- ede-panel instalado, por su SDK (find_package(ede-panel-sdk 3.0))

## Compilar

```sh
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=$PREFIX -DCMAKE_INSTALL_PREFIX=$PREFIX
cmake --build build && cmake --install build
```

Con `$PREFIX` donde están instalados FLTK parcheada y ede-core (en la VM `~/ede-work/install`, en el paquete `/opt/ede`).

## Especificación

- Watcher org.kde.StatusNotifierWatcher (o host si ya hay otro); icono de IconName o IconPixmap; Passive oculto.
- Clic izquierdo Activate, central SecondaryActivate, derecho menú com.canonical.dbusmenu o ContextMenu.

## Pendiente

- IconThemePath con SVG; AttentionIconName.
- Rueda → Scroll.
- LayoutUpdated con el menú abierto.

## Cómo probar

- Elemento simulado (tests/sni-item.py) en un bus de sesión privado.

## Pruebas en la VM

- ⬜ nm-applet --indicator u otro real: icono, menú y clic.
- ⬜ Vacía no ocupa sitio.

## Normas

- Comentarios del código y mensajes de commit en inglés.
- Solo Wayland: nada de X11. Plataforma mínima: Debian 13.
- Si se cambia algo de este fichero (estado, pendientes), actualizarlo en el mismo commit.
