# Synth (ESP32 + PCM5102A)

Proyecto de sintetizador embebido con salida I2S, control por MUX CD4067 y reproduccion de sample WAV desde microSD.

Estado actual:
- Audio general estable y limpio en modo sirena.
- Trigger manual y controles de sintesis operativos.
- Reproduccion de sample WAV integrada con pipeline de mitigacion de ruido (pre-roll, buffer y suavizado).
- Codigo en rama principal actualizado con el merge mas reciente.

## 1) Resumen funcional

El firmware genera una sirena tipo dub con esta cadena principal:
- LFO configurable
- FM sobre VCO cuadrado
- VCA
- Delay con feedback
- Salida I2S a PCM5102A

Adicionalmente:
- Boton verde dispara reproduccion de un WAV desde SD.
- El sample se mezcla con la salida del sintetizador usando una ruta con protecciones anti-click/anti-underrun.

## 2) Estado tecnico actual

Implementado y vigente:
- Modo AUTO/MANUAL con envelope en manual.
- Boton rojo:
  - mantener pulsado: trigger/gate manual
  - pulsacion larga (2 s) y soltar: ciclo del punto de inicio del LFO
- Boton azul: ciclo de forma de onda del LFO.
- Boton blanco: cambio AUTO/MANUAL.
- Boton verde: inicio de sample WAV desde SD.

Mejoras recientes incorporadas al firmware:
- Lectura de sample desacoplada del path critico de audio (tarea de streaming + ring buffer).
- Pre-carga de metadatos WAV para minimizar trabajo al momento de disparo.
- Pre-roll antes de habilitar salida del sample.
- Debounce y supresion temporal de escaneo de controles tras eventos de botones.
- Ajustes de mezcla/ganancia para mantener headroom.

## 3) Requisitos del sample WAV

Formato aceptado:
- WAV PCM16
- 44.1 kHz
- Mono o estereo

Comportamiento de seleccion:
- El firmware usa el primer archivo .wav encontrado en la raiz de la SD.
- Se cachea la ruta preferida para no reescanear constantemente.
- Con pulsacion larga del boton verde y soltar, avanza al siguiente .wav disponible
  en la raiz (ciclo circular).

## 4) Mapeo de pines

### I2S
- BCK: GPIO13
- WS/LRCK: GPIO27
- DIN: GPIO14

### MUX CD4067
- S0: GPIO16
- S1: GPIO17
- S2: GPIO19
- S3: GPIO18
- SIG/OUT (ADC): GPIO35

Canales usados:
- I0/C0: tiempo de delay
- I1/C1: release de envelope (manual)
- I2/C2: frecuencia base VCO
- I3/C3: profundidad FM
- I4/C4: frecuencia LFO
- I5/C5: volumen final
- I6/C6: feedback delay
- I7/C7: volumen de sample (misma curva que I5)
- I8/C8: tempo de sample (centro = velocidad original)

### Botones (INPUT_PULLUP)
- Rojo: GPIO4
- Blanco: GPIO21
- Azul: GPIO22
- Verde: GPIO23

### microSD (SPI)
- CS: GPIO33
- SCK: GPIO25
- MOSI: GPIO26
- MISO: GPIO34

## 5) Controles de usuario

- Rojo:
  - MANUAL: trigger/gate de la sirena mientras se mantiene pulsado
  - Pulsacion larga (2 s) + soltar: cambia punto de inicio del LFO
- Blanco:
  - Alterna AUTO/MANUAL
- Azul:
  - Cicla formas LFO: saw down -> sine -> saw up -> square
- Verde:
  - Toque corto: dispara reproduccion del sample WAV seleccionado.
    Si el sample ya estaba sonando, vuelve a iniciar desde el comienzo (retrigger).
  - Pulsacion larga (2 s) y soltar: cambia al siguiente sample WAV en SD.

Control de balance synth/sample:
- Las perillas I5/C5 e I7/C7 usan la misma curva y zona de silencio. La
  sirena no baja automaticamente al reproducir un sample.
- Cada WAV se analiza completo al seleccionarlo. Se aplica una ganancia fija
  segun su nivel RMS, buscando acercarlo al de la sirena y sin comprimir su
  dinamica. La ganancia se limita para que sus picos no superen la escala
  original; por eso un WAV con picos altos y partes muy bajas puede seguir
  sonando mas suave. Un archivo silencioso permanece silencioso.
- El analisis se ejecuta en segundo plano y prioriza el buffer de reproduccion.
  Si se dispara antes de que termine, el sample espera; los archivos largos
  pueden tardar mas. La ganancia calculada se reutiliza hasta cambiar de WAV.
- El timbre, la frecuencia, los filtros, el delay y el contenido de cada WAV
  influyen en el volumen percibido; no se garantiza una igualdad exacta.
- La perilla en I8/C8 ajusta tempo del sample:
  - Centro: tempo original.
  - Izquierda: mas lento.
  - Derecha: mas rapido.

Rangos nominales de las perillas:

| Perilla | Parametro | Rango | Respuesta |
| --- | --- | --- | --- |
| I0/C0 | Tiempo de delay | 60 a 1800 ms | Lineal; el delay se desactiva en el primer 2 % del recorrido |
| I1/C1 | Release del envelope | 0,1 a 10000 ms | Curva cubica para ajustar con precision colas cortas; solo en MANUAL |
| I2/C2 | Frecuencia base VCO | 10 a 4000 Hz | Curva cuadratica para ampliar el control de graves |
| I3/C3 | Profundidad FM | 0 a 100 % | Lineal: sin modulacion hasta el barrido maximo hacia los agudos |
| I4/C4 | Frecuencia LFO | 0,00001 a 10 Hz | Curva de cuarta potencia para ampliar el control de velocidades lentas |
| I5/C5 | Volumen final | Ganancia 0 a 0,5 | Curva de volumen; silencio en el primer 8 % del recorrido |
| I6/C6 | Feedback delay | 0 a 1 (0 a 100 %) | Lineal; al minimo queda una repeticion sin realimentacion |
| I7/C7 | Volumen sample | Ganancia de control 0 a 0,5 | Misma curva y zona de silencio que I5; ademas se aplica la ganancia fija del WAV |
| I8/C8 | Tempo sample | 0,5x a 1,5x | Lineal por tramos, con una pequena zona central a 1x |

En I3, 0 % mantiene la frecuencia base de I2 y 100 % permite al LFO
barrer desde esa frecuencia hasta 4000 Hz. Los valores intermedios amplian
progresivamente el extremo agudo del barrido; la direccion instantanea depende
de la forma y fase del LFO. Si I2 esta al maximo no queda margen para modular.

El minimo de I4 corresponde a un ciclo de aproximadamente 27 horas y 47 minutos;
la posicion central corresponde a unos 0,625 Hz. El release minimo de I1
controla la caida del envelope al soltar el boton, no la duracion mientras se
mantiene pulsado; el delay puede dejar repeticiones despues. Los graves mas
bajos de I2 pueden atenuarse por los filtros de salida y los altavoces.
Los rangos son nominales: el recorrido real depende del ADC y del hardware.
Con feedback al 100 % las repeticiones pueden acumularse y saturar; bajar I6
o desactivar el delay con I0 para detenerlas.

## 6) Arquitectura de audio

Ruta de sintetizador:
- VCO cuadrado (con PolyBLEP) -> VCA -> delay -> procesamiento final

Ruta de sample:
- SD -> analisis RMS/pico y parser WAV -> ring buffer -> salida sample con
  suavizado/fade y ganancia fija por archivo

Mezcla:
- Se suma salida synth + sample con control de ganancia y protecciones de headroom.

Objetivo de diseno:
- Mantener timbre del synth.
- Evitar crujidos, clicks y artifacts por lectura SD o pulsaciones de botones.

## 7) Parametros de estabilidad relevantes

Estos parametros viven en src/main.cpp y son los mas sensibles para ajustar limpieza/timbre:
- CONTROL_UPDATE_MS
- DEBOUNCE_MS
- SAMPLE_SD_BLOCK_BYTES
- SAMPLE_RING_CAPACITY
- SAMPLE_RING_LOW_WATER
- SAMPLE_PREROLL_SAMPLES
- SAMPLE_TARGET_RMS
- OUTPUT_GAIN
- SAMPLE_OUTPUT_SMOOTH_ALPHA
- SAMPLE_OUTPUT_SLEW_MAX

Respuesta de controles:
- El firmware usa suavizado adaptativo en perillas: respuesta mas rapida cuando el
  cambio de valor es grande y suavizado mas fino en micro-ajustes para evitar
  zipper noise.
- La lectura suavizada sigue acumulandose dentro de la zona muerta, y los
  extremos se ajustan a 0 y 100 % para facilitar el acceso a los limites.
- Cada canal se lee y suaviza por separado; el audio recibe una instantanea
  sincronizada de las perillas. El tiempo de asentamiento y las lecturas
  descartadas reducen el arrastre entre canales del MUX.

Si se ajustan, hacerlo con pruebas A/B cortas y manteniendo build estable en RAM.

## 8) Limitaciones conocidas

- La SD puede variar en latencia segun marca/calidad.
- Con WAV de mala calidad o picos extremos, puede requerirse ajuste fino de mezcla.
- El proyecto prioriza estabilidad embebida dentro de RAM del ESP32 (sin PSRAM externa).

## 9) Compilacion y carga

Compilar:

```powershell
pio run
```

El firmware utiliza el driver I2S heredado y se ha compilado con la plataforma
`espressif32` 6.12.0. La version 9.0.0 no incluye el encabezado
`driver/i2s.h` requerido por este proyecto. Si aparece ese error, fijar
`platform = espressif32@6.12.0` en `platformio.ini` antes de compilar.

Subir (ejemplo COM3):

```powershell
pio run -t upload --upload-port COM3
```

Monitor serie:

```powershell
pio device monitor -b 115200
```

## 10) Glosario de audio y sintesis

- Sirena dub: timbre de sirena electronica con ecos repetitivos y caracter performativo.
- Sintesis modular: enfoque por bloques (LFO, VCO, VCA, delay) encadenados en serie o paralelo.
- Cadena de senal: orden de procesamiento del audio desde la generacion hasta la salida.
- VCO (Voltage Controlled Oscillator): oscilador principal que define el tono base.
- LFO (Low Frequency Oscillator): oscilador de baja frecuencia usado para modular parametros.
- FM (Frequency Modulation): modulacion de frecuencia, donde una senal altera la frecuencia de otra.
- Profundidad FM: magnitud del barrido FM aplicado al VCO.
- Frecuencia base: valor central del VCO antes de aplicar modulaciones.
- Forma de onda: geometria del ciclo (seno, sierra, cuadrada) que define el color timbrico.
- Fase: posicion instantanea dentro del ciclo de una onda periodica.
- Trigger: evento de disparo puntual para iniciar una accion (por ejemplo, envelope o sample).
- Gate: estado sostenido on/off que mantiene activa una etapa.
- Envelope (ADSR simplificado): curva de amplitud en el tiempo (attack/decay/sustain/release).
- Attack: tiempo de subida inicial del nivel al disparar.
- Decay: tiempo de transicion desde nivel maximo al sustain.
- Sustain: nivel sostenido mientras la nota permanece activa.
- Release: tiempo de caida del nivel al soltar gate/trigger.
- VCA (Voltage Controlled Amplifier): etapa de ganancia/volumen controlada.
- Ganancia: factor de amplificacion o atenuacion.
- Headroom: margen disponible antes de saturacion o clipping.
- Saturacion suave: compresion no lineal gradual para redondear picos.
- Clipping: recorte por exceder el rango maximo representable.
- Delay: efecto de repeticion temporal de la senal.
- Tiempo de delay: separacion temporal entre original y repeticion.
- Feedback: porcion de la repeticion que vuelve al delay para generar colas sucesivas.
- Mix dry/wet: balance entre senal original (dry) y procesada (wet).
- Dry: ruta sin efecto.
- Wet: ruta procesada por el efecto.
- Filtro paso-bajo (LP): atenua altas frecuencias, suavizando el sonido.
- DC offset: desplazamiento del centro de la onda respecto de cero.
- DC block: filtro que elimina componente continua (offset DC).
- Aliasing: artefactos espectrales por discontinuidades o contenido sobre Nyquist.
- PolyBLEP: tecnica anti-alias para ondas con transiciones abruptas.
- Duty cycle: proporcion de tiempo en estado alto de una onda pulso/cuadrada.
- Sample rate: muestras por segundo del sistema de audio.
- Buffer de audio: bloque de muestras procesado/escrito por iteracion.
- Ring buffer: buffer circular productor-consumidor para desacoplar tareas.
- Underflow/underrun: faltan muestras a tiempo para la salida de audio.
- Jitter temporal: variacion en tiempos de procesamiento que puede causar artifacts.
- SPI: bus serie para periféricos (microSD en este proyecto).
- I2S: interfaz digital de audio hacia el DAC PCM5102A.
- DAC (PCM5102A): convertidor digital-analogico de salida.
- DMA: transferencia de memoria sin cargar CPU en cada muestra.
- Zipper noise: ruido por cambios discretos bruscos en parametros de control.
- Deadband: zona donde cambios pequenos se ignoran para reducir jitter.
- Debounce: filtrado temporal para lecturas estables de botones.
- Pre-roll: precarga de buffer antes de habilitar salida para evitar cortes iniciales.
- Slew limiting: limitacion de salto entre muestras/valores consecutivos.
- Smooth alpha: factor de suavizado exponencial (filtro de primer orden).
- Monofonia de sample: mezcla a un solo canal interno antes de salida estereo duplicada.
- Estereo duplicado: misma muestra en L/R cuando no hay panoramizacion independiente.
- Escaneo round-robin: lectura ciclica de entradas analógicas para repartir carga.
- MUX CD4067: multiplexor analógico 16:1 para concentrar lecturas ADC.
- Latencia percibida: retardo audible entre accion y respuesta sonora.
- Ruta critica de audio: seccion que debe cumplir tiempo real estricto por buffer.
- Contencion de recursos: competencia entre tareas por CPU/bus que degrada audio.

## 11) Estado de rama principal

La rama main contiene los cambios de limpieza de audio y reproduccion SD integrados via PR reciente.

Si en el visor de tu IDE no aparece de inmediato el ultimo commit:
- refresca/fetch del repositorio
- recarga la vista de grafo
- verifica que estas mirando exactamente este repo Synth y no otro de la workspace

Comando rapido de verificacion:

```powershell
git log --oneline --decorate -n 5
```
