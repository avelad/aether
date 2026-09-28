# Home: cuadrícula compacta

Dirección acordada: cuadrícula, acceso directo y menos desplazamientos. La hora debe ocupar menos. Se descartan tareas, listas y tarjetas grandes; las propuestas anteriores no están aprobadas. La dirección se ha implementado en `components/app_launcher/app_launcher.c`; las vistas conceptuales anteriores sirven como referencia, no como prueba de LVGL.

## Composición

Hora únicamente en la barra de estado existente, sin reloj grande duplicado ni panel lateral. Fecha compacta en el centro de la barra superior en todas las apps, sin el texto «Aplicaciones». El resto del área pertenece a las apps, con icono de identidad y nombre completo debajo, sin superficie de tarjeta alrededor de cada celda.

Vertical: objetivo de cuatro columnas y hasta seis filas. Horizontal: objetivo de ocho columnas y tres filas (24 posiciones), conservando los iconos ampliados y nombres completos. Vertical se mantiene en cuatro columnas. La vista conceptual muestra las 21 apps sin accesorio en una página en ambas orientaciones. NFC puede añadirse cuando se conecta el teclado. El catálogo real tiene además Apagado: 22 apps sin accesorio y 23 con NFC. La regresión comprueba ambos paneles, seis idiomas y cuatro ángulos con las fuentes reales.

Horizontal no replica una columna vertical: aprovecha el ancho y evita panel lateral. En conversación estrecha la vista horizontal se redistribuye por legibilidad; ese fallback del mockup no representa la composición física del panel.

## Nombres completos y capacidad

Conservar nombres completos, sin `LV_LABEL_LONG_MODE_DOTS`. Usar `LV_LABEL_LONG_MODE_WRAP` con altura suficiente. Reservar habitualmente dos líneas, pero no fijar una altura que recorte una traducción más larga. Medir todos los nombres con la fuente LVGL real: para nombres sin espacios, priorizar anchura suficiente antes de cortar entre letras. No reducir la fuente para forzar columnas.

Iconos reales de 108 px en vertical y 104 px en horizontal; símbolos existentes de 40 px escalados a 1,125×. Celdas repartidas sobre el ancho disponible. Márgenes de página de 24/16 px, separaciones de columna de 16/12 px y de fila de 8 px. La altura se mide por fila. Esto conserva las tres filas horizontales sin reservar una segunda línea de texto a todas las filas porque un único nombre la necesite.

Los nombres que exceden el ancho y no tienen espacios se reparten en dos líneas de anchura equilibrada, sin letras huérfanas y sin perder caracteres. Si caben en una línea, se conservan enteros. La identidad, las etiquetas fuera de la home y los IDs guardados no cambian.

Calcular columnas/filas desde el área final y las medidas de las etiquetas. Si las 21/22 apps caben realmente, no mostrar pager, flechas ni puntos. Si el catálogo crece o un idioma requiere más espacio, paginar horizontalmente y mostrar indicadores solo con varias páginas. Mantener el orden por ID, arrastre y acceso directo con un toque. Sin categorías, favoritos obligatorios ni pantallas intermedias.

## Pantallas y ajustes

TFT 540 × 1168 y AMOLED 568 × 1232. La home oculta la navegación y conserva barra de estado de 48 px: área antes de insets internos de 540 × 1120/568 × 1184 vertical y 1168 × 492/1232 × 520 horizontal. Medir el contenido real de los contenedores después de safe areas; no descontar insets dos veces. Conservar mínimo táctil de 88 px y estándar de 96 px. Ambos paneles son físicamente similares; otras densidades futuras necesitan perfil físico del panel.

- Fondo: conservar seis colores y `launcher/bg`.
- Orden: conservar `launcher/order`, por IDs. Restablecer solo el orden, sin alterar fondo u otras preferencias.
- Hora/fecha: respetar formatos, idioma y zona horaria mediante `os_time_clock/date`. Se elimina el reloj grande de la home; no hace falta un interruptor nuevo para restaurarlo. La fecha se muestra en la barra superior en todas las apps.
- Orientación: conservar 0/90/180/270 y override horizontal temporal del teclado. No añadir autorrotación por IMU.
- SD/GPS/radios/modo avión: mantener posición y explicación de requisitos al tocar una app no disponible. No usar gates como filtro para esconder apps o ganar espacio.
- Accesorio: conservar ocultación de `needs_keyboard` sin hardware, sin borrar IDs guardados.
- Notificaciones, brillo y apagado: conservar shell y ajustes actuales. El gesto de shade continúa en la barra de estado.

## Refactor LVGL

Separar modelo, cálculo de layout y vista. Eliminar bloque fijo del reloj y las cuatro celdas ficticias descontadas de la primera página. Flex con ROW_WRAP, columnas repartidas y filas medidas para las apps; el orden de los hijos conserva el orden visual usado en el arrastre. No introducir scrollers verticales anidados.

Preservar ancla por ID al cambiar orientación, idioma o disponibilidad, ya que el número de página puede cambiar con la capacidad. Cancelar arrastre y ghost antes de recomponer al rotar. Guardar en NVS al confirmar orden, no al rotar ni durante cada movimiento. Mantener supresión de apertura tras drag.

## Validación y prueba en hardware

Renderizar LVGL real con TFT/AMOLED y cuatro ángulos, en seis idiomas, todos los nombres y con/sin accesorio. Verificar número de páginas real, bounds de labels, targets, esquinas y última fila. Comprobar actualización de gates, persistencia, reset, app nueva/eliminada y rotación durante edición. La cuadrícula conceptual no sustituye revisión física ni goldens del simulador.

Las ocho columnas y tres filas se han comprobado en ambos paneles con las fuentes e iconos definitivos, en los seis idiomas. Los nombres largos usan wrap equilibrado y la capacidad se calcula con las alturas reales.

La regresión reproducible es `python3 test/host/run_launcher.py --shots /tmp/aether-home-shots`; también forma parte de `test/ui/run.sh`. Para memoria: `python3 test/host/run_launcher.py --sim sim/build-asan/aether_sim`. Usa SD y NVS aisladas y fuerza un catálogo mayor para comprobar paginación real mediante swipe, preservación de página, reordenado y rotación durante una pulsación larga.

La fecha está integrada en la barra superior en todas las apps, recuperando altura para la cuadrícula y actualizándose cada segundo con el cambio de día.
