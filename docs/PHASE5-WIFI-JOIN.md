# Unirse a una red Wi-Fi — decisiones y lo que queda por construir

La pantalla de **información** de una red está construida. **Acceder** no, y
espera a que exista el coprocesador. Este documento fija las cinco decisiones
que se tomaron antes de escribir nada y describe lo aplazado con detalle
suficiente para implementarlo sin volver a discutirlo.

Mockup del flujo completo (siete pantallas y la tabla de errores):
<https://claude.ai/code/artifact/bee28a04-5649-4826-bc8c-1baa8ce7981c>

---

## 1. Las cinco decisiones

| # | Cuestión | Decidido |
|---|---|---|
| 1 | Dónde vive la contraseña | **Añadir `nvs_keys` y activar el cifrado de NVS** antes de que exista Wi-Fi |
| 2 | Redes guardadas | **Guardar la contraseña, no reconectar jamás sin que lo pidan** |
| 3 | Al desconectar | **Remote ID vuelve automáticamente** |
| 4 | MAC aleatoria por red | **No: MAC real siempre** |
| 5 | Campo de contraseña | **Enmascarado, con botón «mostrar»** |

### 1.1 El cifrado no está hecho y bloquea el guardado

`PHASE5-ANALYSIS §3.2` decidió hace tiempo que las credenciales viven en el P4,
en NVS. Al ir a implementarlo apareció que esa mitad nunca se montó:

- `partitions.csv` **no tiene partición `nvs_keys`**.
- Ni `CONFIG_NVS_ENCRYPTION` ni `CONFIG_SECURE_FLASH_ENC_ENABLED` están
  activados. Lo que sí aparece en `sdkconfig` es `CONFIG_SOC_FLASH_ENC_SUPPORTED`
  y compañía, que son **capacidades del chip**, no configuración: es fácil
  leerlas por encima y creer que está resuelto.

Guardar hoy una contraseña la deja legible para quien vuelque la flash.

**Esto tiene que aterrizar antes de que exista el primer aparato con datos
dentro**, porque es un cambio de tabla de particiones: hacerlo ahora no cuesta
nada, hacerlo después obliga a migrar. No es urgente esta semana —no hay
aparatos— pero sí es lo primero de la parte de Wi-Fi.

### 1.2 Por qué no se reconecta sola

En un teléfono, reconectar al llegar a casa es comodidad. Aquí significa que el
aparato **apaga el receptor de aeronaves por su cuenta**, sin decirlo, y el
motivo (estás cerca de tu router) no es evidente cuando lo notes. La contraseña
se recuerda para no reescribirla; unirse es siempre un acto explícito.

La simetría con el modo avión es deliberada pero no idéntica: salir del modo
avión **no** restaura nada, porque restaurar significaría transmitir sin
permiso. Desconectar del Wi-Fi **sí** devuelve Remote ID, porque ese sólo
recibe, y porque es lo que hace aceptable el intercambio: el aviso previo puede
prometerlo.

---

## 2. Lo construido: la pantalla de información

Todo lo que muestra viene de **haber escuchado**. Los campos que sólo existen
estando dentro de la red —dirección, pasarela, DNS— están **ausentes**, no en
guiones: una columna de guiones no informa, sólo parece rota. Aparecerán con la
sección que pueda rellenarlos.

Tampoco hay botón de «Acceder». Unirse necesita el coprocesador, y la regla de
esta base de código es que un control que no puede funcionar es peor que ningún
control (la baldosa de captura de `os_ctrl` la sigue igual).

| Grupo | Campos |
|---|---|
| Señal | Ahora (dBm + barras), últimos 60 s (traza dibujada del anillo `hist[]`) |
| Red | Seguridad, canal, banda, PHY, BSSID, escuchada durante, balizas |

La traza se escala a su propio mínimo y máximo, con un suelo de 6 dB, para que
una señal estable se lea como estable y no como una línea pegada al borde.

`scan_phy_str()` se movió de `app_wifi` a `scan_table` al construir esto: una
segunda copia es exactamente cómo volvería el bug de «nax» (11n + 11ax
concatenados sin separador).

---

## 3. Lo aplazado: acceder a una red

### 3.1 El aviso va antes de la contraseña

El paso que un teléfono no necesita. Unirse a una red **detiene Remote ID** —el
C6 ejecuta el sniffer o esp-hosted, nunca los dos (`ARCHITECTURE §8.1`)— y el
usuario no puede deducirlo. Pedir la contraseña y avisar después es el orden
equivocado: para entonces ya ha invertido esfuerzo.

El aviso debe prometer que **al desconectar, Remote ID vuelve** (decisión 3), y
mencionar que **la Ethernet por cable no tiene este coste**: `svc_net` no toca
el coprocesador, así que da hora, teselas y OTA con el receptor escuchando.

### 3.2 Estado de conexión: publicar la fase, no un spinner

El progreso debe decir por dónde va —modo cambiado, asociado, IP obtenida—
porque **tres de las siete causas de fallo sólo se distinguen sabiendo hasta
dónde llegó**. Un spinner sin fase obliga a adivinar, y adivinar es lo que
produce el mensaje inútil «no se pudo conectar».

### 3.3 Errores

| Causa | Qué dice | Qué puede hacer el usuario |
|---|---|---|
| Contraseña rechazada | «Contraseña incorrecta.» | Reescribirla. **El campo conserva lo tecleado**: borrarlo castiga un error de una letra, que en una WPA de 20 caracteres escrita con el pulgar es lo normal. |
| Fuera de alcance | «No se encuentra la red.» | Acercarse. **Nunca volver a pedir la contraseña**: no es lo que falló. |
| Asociado, sin IP | «Conectado, pero no dio dirección IP.» | Distinguirlo importa: la contraseña *era* correcta. |
| Portal cautivo | «Exige iniciar sesión en un navegador.» | Nada — **Aether no tiene navegador**. Hoteles y aeropuertos no van a funcionar, y hay que decirlo. |
| WPA3 obligatorio | «Exige WPA3, no admitido.» | Nada. Decirlo **al leer la baliza**, antes de pedir contraseña. |
| Modo avión activo | Ya cubierto por el mensaje de cinco segundos que existe. | Apagarlo, o encender sólo el Wi-Fi. |
| El coprocesador no responde | «El coprocesador de radio no responde.» | El más feo: hay que **volver al modo sniffer y confirmar que Remote ID revive**. Un cambio de modo a medias deja el aparato sin ninguna radio. |
| Red oculta | No aparece, por definición. | Necesita «Otra red…» con SSID y seguridad a mano. Pantalla aparte. |

### 3.4 Pendiente de decidir con la placa delante

- **Redes guardadas en la lista**: iOS separa «Mis redes» de «Otras redes». Con
  la decisión 2 (no reconectar sola) la separación sigue siendo útil como
  memoria de contraseña, pero no urge hasta que haya contraseñas.
- **Reintentos**: cuántos y con qué espera antes de rendirse.
- **Qué pasa si Remote ID no revive** al volver del modo hosted.

---

## 4. Lo que este trabajo destapó

**`svc_scan` no era del todo un servicio.** El arranque estaba centralizado
desde hacía tiempo, pero el *sondeo* seguía siendo efecto secundario de una app:
cuatro apps llamaban a `svc_scan_poll()` desde sus propios temporizadores y nadie
más. La pantalla de Wi-Fi de Ajustes fue el primer consumidor que no es una app,
y mostraba cero redes mientras el escáner corría y tenía doce. Ahora lo mueve
`os_core`.
