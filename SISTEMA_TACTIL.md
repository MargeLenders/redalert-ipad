# Sistema Táctil y Control de Gestos en Red Alert

Este documento describe la arquitectura, la implementación técnica y el comportamiento de cada gesto táctil en la adaptación móvil de Command & Conquer: Red Alert (1996).

---

## 1. Arquitectura General e Integración

El sistema táctil actúa como una **capa de traducción e intermediación** entre los eventos multitáctiles nativos de **SDL2** y la máquina de estados del motor original de Red Alert (1996).

En lugar de reescribir la lógica interna del juego en `CODE/`, el subsistema táctil convierte los toques y deslizamientos en:
1. **Mensajes estándar de ratón Win32**: `WM_LBUTTONDOWN`, `WM_LBUTTONUP`, `WM_MOUSEMOVE`, `WM_RBUTTONDOWN`, `WM_RBUTTONUP`.
2. **Pulsos y modificadores de teclado virtual Win32**: `VK_LEFT`, `VK_RIGHT`, `VK_UP`, `VK_DOWN`, `VK_CONTROL`, `VK_1`..`VK_4`, `VK_S`, `VK_X`, `VK_ESCAPE`.

```
                    [ Pantalla Táctil (iOS / Android / Simulador) ]
                                          │
                                          ▼
                [ Eventos SDL2: FINGERDOWN, FINGERMOTION, FINGERUP ]
                                          │
                   ┌──────────────────────┴──────────────────────┐
                   ▼                                             ▼
        [ HUD Táctico Virtual ]                     [ Gestos Tácticos ]
         (mobile_touch_hud.h)                     (mobile_touch_gesture.h)
                   │                                             │
                   │                              ┌──────────────┴──────────────┐
                   │                              ▼                             ▼
                   │                   [ Scroll a 2 dedos ]           [ Selección rápida ]
                   │                     (mobile_pan.h)             (mobile_rubber_band.h)
                   │                              │                             │
                   └──────────────────────┬───────┴─────────────────────────────┘
                                          ▼
               [ Cola de Mensajes de Entrada de Windows (Win32 Shim) ]
                    - WM_MOUSE* / WM_LBUTTON* / WM_RBUTTON*
                    - WM_KEYDOWN / WM_KEYUP / Modificadores
                                          │
                                          ▼
                       [ Lógica Original del Motor C&C (CODE/) ]
```

---

## 2. Catálogo de Gestos Táctiles

### 2.1. Tocar con un dedo (Single Tap)
- **Acción:** Clic izquierdo primario (`WM_LBUTTONDOWN` + `WM_LBUTTONUP`).
- **Punto de activación:** Coordenada exacta donde se inició el toque.
- **Tolerancia de movimiento (*slop*):** 6 píxeles. Si el dedo se desplaza menos de 6 px entre el contacto inicial y el despegue, se descarta el arrastre y se procesa como un *tap* limpio.
- **Comportamiento en juego:**
  - **Terreno:** Selecciona una unidad o estructura; si ya hay unidades seleccionadas, emite la orden de movimiento o ataque.
  - **Construcción:** Despliega una estructura previamente terminada en la celda del mapa pulsada.
  - **Interfaz / Barra lateral:** Pulsa iconos de construcción, botones del menú principal y diálogos de opciones.
  - **Cinemáticas (FMV):** Salta el video activo inyectando una pulsación de tecla Escape (`VK_ESCAPE`).

### 2.2. Arrastrar con un dedo (Single Finger Drag)
- **Acción:** Selección múltiple mediante recuadro táctico (*Rubber-Band Selection*).
- **Activación:** Se supera el margen de 6 px desde la posición inicial del dedo.
- **Comportamiento del flujo de eventos:**
  1. Al cruzar el umbral de 6 px, emite `WM_LBUTTONDOWN` en la coordenada inicial del toque y activa la visibilidad del cursor del ratón (`MobileTouchCursorHidden = false`).
  2. A medida que el dedo se mueve, genera ráfagas continuas de `WM_MOUSEMOVE` para dibujar y actualizar el rectángulo elástico de selección.
  3. Al soltar el dedo, emite `WM_LBUTTONUP` en la posición final y oculta nuevamente el cursor.
- **Confirmación rápida de caja (*Fast Rubber-Band Commit*):** Mediante `MobileRubberBand_ShouldCommitCandidateOnRelease`, si el arrastre superó los 4 px de diagonal, la caja de selección se confirma obligatoriamente al soltar, incluso si los frames intermedios de renderizado no llegaron a registrar el estado elástico.

### 2.3. Mantener pulsado con un dedo (Long Press)
- **Acción:** Clic derecho (`WM_RBUTTONDOWN` + `WM_RBUTTONUP`).
- **Umbral de tiempo:** $\ge 650\text{ ms}$ sostenidos dentro del radio de tolerancia de 6 px.
- **Comportamiento en juego:**
  - Cancela la orden actual y deselecciona todas las unidades activas (`Unselect_All`).
  - Cancela el modo de colocar edificios, el modo de reparación o el modo de venta.
- **Transición suave a arrastre:** Si tras completarse la pulsación larga el jugador mantiene el dedo y comienza a deslizarlo, el sistema permite iniciar una selección de caja de manera natural.

### 2.4. Tocar con dos dedos (Two-Finger Tap)
- **Acción:** Clic derecho instantáneo sin espera de retardo.
- **Detección:**
  - El segundo dedo entra en contacto con la pantalla dentro de los primeros 300 ms respecto al primer dedo.
  - Ambos dedos se levantan en un intervalo inferior a 350 ms totales.
  - No se ha producido desplazamiento de paneo.
- **Punto de ejecución:** Punto medio geométrico entre ambos dedos:
  $$\left(\frac{x_1 + x_2}{2}, \frac{y_1 + y_2}{2}\right)$$
- **Propósito:** Ofrece una vía rápida y ergonómica para deseleccionar o cancelar colocaciones sin requerir la espera del *long press*.

### 2.5. Desplazar con dos dedos (Two-Finger Pan / Scroll del mapa)
- **Acción:** Mover la vista y la cámara del campo de batalla.
- **Comportamiento y seguridad:**
  - Al detectar el segundo dedo, si existía una selección de caja o pulsación de un dedo en progreso, se cancela inmediatamente con `WM_LBUTTONUP` para prevenir selecciones no deseadas.
- **Mecanismo del acumulador (`mobile_pan.h`):**
  - Los deltas normalizados de movimiento táctil ($\Delta x, \Delta y$) se escalan a la resolución lógica del viewport:
    $$\Delta X_{\text{píxeles}} = \Delta x \times \text{ancho\_lógico}, \quad \Delta Y_{\text{píxeles}} = \Delta y \times \text{alto\_lógico}$$
  - Los valores se van sumando en acumuladores de punto flotante.
  - Cada vez que el acumulador alcanza el umbral de **24.0 unidades**, se genera un pulso de tecla direccional (`VK_LEFT`, `VK_RIGHT`, `VK_UP`, `VK_DOWN`) y se resta el umbral del acumulador.

---

## 3. Visibilidad y Ocultación del Cursor

En plataformas móviles, mostrar permanentemente una flecha estática de ratón bajo el dedo genera ruido visual.

- **Oculto por defecto (`MobileTouchCursorHidden = true`):**
  - Durante toques sencillos, navegación por menús y paneo con dos dedos, el cursor clásico se mantiene oculto.
- **Activación puntual durante el arrastre:**
  - El cursor únicamente se dibuja en pantalla cuando se entra en modo de arrastre de selección múltiple, facilitando ver los límites exactos del rectángulo de selección. Al soltar, se apaga de nuevo.

---

## 4. Botonera Táctica Virtual (Mobile Touch HUD)

Superpuesta en el lateral de la pantalla (en modo apaisado) o sobre el deck inferior (en modo vertical), esta barra flotante sustituye los atajos de teclado esenciales de un RTS de PC:

| Botón | Gesto | Acción en el juego | Tecla simulada |
| :--- | :--- | :--- | :--- |
| **TOGGLE** | Tap simple | Pliega o despliega la botonera para maximizar el área visible. | — |
| **FORCE ATTACK** | Tap corto (< 300 ms) | **Modo Latch (Bloqueo):** Fija Ctrl activo. El próximo tap en el mapa ejecuta ataque forzado al suelo/aliados y se desactiva solo. | `VK_CONTROL` (sostenido hasta el ataque) |
| **FORCE ATTACK** | Mantener (> 300 ms) | **Modo Hold:** Mantiene activo el modificador Ctrl mientras el dedo esté presionado. | `VK_CONTROL` |
| **GRUPOS (1 a 4)** | Tap simple | Selecciona las unidades asignadas a ese número de grupo. | `VK_1` .. `VK_4` |
| **GRUPOS (1 a 4)** | Doble tap (< 400 ms) | Selecciona el grupo y centra la cámara inmediatamente sobre él. | `VK_1` .. `VK_4` (doble) |
| **GRUPOS (1 a 4)** | Pulsación larga ($\ge 350\text{ ms}$) | Asigna las unidades seleccionadas a dicho grupo (`Ctrl + 1..4`). | `VK_1` .. `VK_4` con `MOBILE_KEY_FORCE_CTRL_LPARAM` |
| **STOP** | Tap simple | Frena en seco todas las unidades seleccionadas. | `VK_S` |
| **SCATTER** | Tap simple | Dispersa las unidades en formación para evadir aplastamientos o ataques de área. | `VK_X` |

---

## 5. Modo Vertical y Gesto Swipe de Construcción

Cuando el dispositivo se encuentra en orientación vertical (*Portrait Mode*), la interfaz se recompone adaptando la barra de construcción en dos franjas horizontales (edificios y unidades):

- **Gesto de barrido (*Cameo Swipe*):**
  - Al deslizar el dedo horizontalmente sobre la franja de edificios o unidades con un recorrido $> 20\text{ px}$, el sistema emite automáticamente un clic virtual sobre los botones de scroll de la barra lateral:
    - Edificios arriba/abajo: coordenadas virtuales `(516, 384)` y `(548, 384)`.
    - Unidades arriba/abajo: coordenadas virtuales `(586, 384)` y `(618, 384)`.
  - Permite recorrer el catálogo de producción de forma táctil y fluida sin tener que acertar a los diminutos botones de flecha originales.

---

## 6. Parámetros Técnicos y Constantes

| Parámetro | Valor | Archivo de origen |
| :--- | :--- | :--- |
| Tolerancia de arrastre (*Drag Slop*) | `6 px` | `mobile_touch_gesture.h` |
| Tiempo para Clic Derecho por Long Press | `650 ms` | `mobile_touch_gesture.h` |
| Ventana para registro del 2º dedo en tap doble | `300 ms` | `mobile_touch_gesture.h` |
| Duración máxima de tap con dos dedos | `350 ms` | `mobile_touch_gesture.h` |
| Umbral de acumulación de scroll de cámara | `24.0 f` | `mobile_pan.h` |
| Tolerancia de confirmación rápida de caja | `4 px` | `mobile_rubber_band.h` |
| Límite corto vs prolongado en botón Ataque Forzado | `300 ms` | `mobile_touch_hud.h` |
| Tiempo de pulsación larga para asignar grupo | `350 ms` | `mobile_touch_hud.h` |
| Intervalo para doble tap en centrado de grupo | `400 ms` | `mobile_touch_hud.h` |
| Umbral de recorrido para swipe de construcción | `20 px` | `ra_portrait_layout.h` |

---

## 7. Archivos de Referencia en el Repositorio

- [`PORT/MAC/include/mobile_touch_gesture.h`](PORT/MAC/include/mobile_touch_gesture.h): Máquina de estados táctil principal.
- [`PORT/MAC/include/mobile_pan.h`](PORT/MAC/include/mobile_pan.h): Conversión de deltas táctiles a pulsos de scroll de cámara.
- [`PORT/MAC/include/mobile_rubber_band.h`](PORT/MAC/include/mobile_rubber_band.h): Lógica de confirmación rápida de rectángulos de selección.
- [`PORT/MAC/include/mobile_touch_hud.h`](PORT/MAC/include/mobile_touch_hud.h): Botonera táctica virtual (Ctrl, Stop, Scatter, Grupos).
- [`PORT/MAC/include/ra_portrait_layout.h`](PORT/MAC/include/ra_portrait_layout.h): Adaptación de layout vertical y detección de swipe en producción.
- [`PORT/MAC/src/mac_sdl_runtime.cpp`](PORT/MAC/src/mac_sdl_runtime.cpp): Bucle de eventos SDL2 y cola de mensajes Win32.
- [`tests/mobile_touch_gesture_test.cpp`](tests/mobile_touch_gesture_test.cpp): Batería de pruebas unitarias de todos los gestos táctiles.
