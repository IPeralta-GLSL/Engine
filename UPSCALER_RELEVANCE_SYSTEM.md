# Sistema de Relevancia Semántica para Upscaling Temporal

Documento técnico de diseño. Objetivo: guiar la generación de un buffer por píxel de
"relevancia" derivado de tags de objeto (ECS), para alimentar el upscaler temporal.
Aplica a FSR 3.1 (de forma limitada) y al upscaler propio (de forma completa).

---

## 1. Concepto

El upscaling temporal acumula history entre frames. No todos los píxeles deben tratarse
igual: un píxel de una cara/ojo en movimiento es perceptualmente crítico y propenso a
ghosting; un píxel de entorno estático tiene history fiable y debe acumularse fuerte para
estabilidad.

El sistema de relevancia asigna a cada píxel, según la **clase semántica del objeto** que lo
genera, un conjunto de parámetros que modulan cómo el upscaler reconstruye ese píxel.

Flujo:
```
tags ECS (por objeto/archtype)
   -> parámetros de relevancia por clase
   -> buffer por píxel (classId + canales) escrito durante el render
   -> upscaler lo consume para modular acumulación / clamp / sharpen
```

---

## 2. Clases de objeto (tags)

Clases base propuestas. Cada una mapea a un `classId` entero estable.

| classId | tag            | descripción                                  |
|---------|----------------|----------------------------------------------|
| 0       | `environment`  | geometría estática (suelo, paredes, rocas)   |
| 1       | `prop`         | objetos potencialmente móviles/animados      |
| 2       | `character`    | cuerpos skinned/animados (genérico)          |
| 3       | `face`         | piel/cara (subclase de character)            |
| 4       | `eyes`         | ojos (subclase perceptualmente crítica)      |
| 5       | `hair`         | pelo / fibras finas (a menudo alpha-test)    |
| 6       | `foliage`      | vegetación (animada, transparencia)          |
| 7       | `particles`    | partículas / VFX                             |
| 8       | `transparency` | vidrio, agua, superficies translúcidas       |
| 9       | `sky`          | cielo / fondo procedural                     |

Notas:
- `face`, `eyes`, `hair` son subclases de `character`; se distinguen porque su tratamiento
  difiere mucho (ver §4).
- Las clases se autorizan en el ECS como componente/atributo (`RelevanceTag`) sobre
  prims/archtypes, con override por material si hace falta (p.ej. pelo dentro de un mesh de character).

---

## 3. Canales por píxel

El sistema produce uno o varios canales por píxel. Dos niveles:

**Nivel A (compatible FSR3):** un único canal `reactive` en [0,1].
- 0 = history fiable, acumular normal.
- 1 = píxel "reactivo": no acumular history (se trata como recién renderizado).

**Nivel B (upscaler propio):** buffer multicanal. Propuesta `RGBA8`:
- `R = reactive`        [0,1]  (igual que Nivel A)
- `G = historyConfidence` [0,1] confianza en la history reprojeta (0 = descartar)
- `B = detailBias`      [0,1]  sesgo de detalle/sharpen post-reconstrucción
- `A = classId`         normalizado (classId/255) o buffer aparte `R32_UINT` para ID exacto

Opcional buffer auxiliar `objectId` (`R32_UINT`) para lookup exacto de clase/instancia y
para depuración. El upscaler propio puede usar `classId` para ramas por clase.

---

## 4. Parámetros por clase (valores sugeridos, punto de partida)

`reactive` alto => menos acumulación (evita ghosting, pero más ruido/aliasing).
`historyConfidence` alto => más peso a history (más estable, más riesgo de ghosting).
`detailBias` alto => más sharpen/detail (cuidado con artefactos en piel).

| clase        | reactive | historyConfidence | detailBias | rationale |
|--------------|----------|-------------------|------------|-----------|
| environment  | 0.0      | 1.0               | 0.5        | estático: acumular fuerte, estable |
| prop         | 0.2      | 0.8               | 0.5        | puede moverse: MV fiables, acumulación media |
| character    | 0.35     | 0.7               | 0.4        | skinned: MV precisos, evitar ghosting |
| face         | 0.45     | 0.6               | 0.3        | piel: sensible a ghosting y a over-sharpen |
| eyes         | 0.6      | 0.5               | 0.6        | specular de alta frecuencia; crítico, poco blur |
| hair         | 0.7      | 0.4               | 0.5        | fibras finas/alpha: flicker, reactivo |
| foliage      | 0.7      | 0.4               | 0.4        | animada + transparencia: reactivo |
| particles    | 1.0      | 0.0               | 0.3        | sin history fiable: totalmente reactivo |
| transparency | 0.9      | 0.1               | 0.3        | refracción/reflejo no reprojeta bien |
| sky          | 0.0      | 1.0               | 0.2        | fondo estable, poco detalle que sharpen |

Estos valores son **autorizables** (por clase y con override por objeto/material). Deben
exponerse como atributos editables en el editor, no hardcodeados.

### 4.1 Tratamiento específico de cara/ojos
- **Ojos:** el specular highlight es de alta frecuencia y se desplaza sub-píxel con la mirada.
  Acumular fuerte produce "estelas" en el brillo. `reactive` alto + clamp de color más estricto
  en el vecindario. En el upscaler propio, considerar un clamp gamma menor y preservar el pico
  specular (no promediarlo hacia abajo).
- **Piel/cara:** gradientes suaves; el over-sharpen genera halos/artefactos. `detailBias` bajo,
  `reactive` medio-alto en expresiones (MV de blendshapes). Evitar que el denoiser/upscaler
  "plancha" el detalle de poros/textura.
- **Pelo:** hebras finas con alpha-test; el history reprojeta mal entre hebras => flicker.
  `reactive` alto; si el upscaler lo soporta, tratar como transparencia.

---

## 5. Generación del buffer por píxel

### 5.1 Path raster (recomendado para empezar)
- Durante el GBuffer/forward, escribir `classId` en **stencil** o en un target `R8_UINT`/`R32_UINT`.
- `classId` se obtiene de un dato por instancia/material (constante) derivado del tag ECS.
- Un pase ligero (o el mismo GBuffer) convierte `classId` -> canales de relevancia usando una
  **tabla de parámetros por clase** (CB o structured buffer indexado por classId).
- Ventaja: barato y exacto; el stencil ya puede existir para otros efectos.

### 5.2 Path RT (más costoso)
- Hay que arrastrar `classId`/materialId en el **payload del rayo** o en los datos bindless de
  material, y escribirlo al hacer shading del hit.
- Coste extra de payload/ancho de banda; por eso FSR arranca en raster y el soporte RT de
  relevancia llega después.

---

## 6. Consumo por el upscaler

### 6.1 FSR 3.1 (limitado)
- FSR3 solo acepta una **reactive mask** opcional (un float por píxel).
- Se colapsa el sistema a `reactive` (Nivel A). No se pueden pasar clases ni canales ricos.
- Se entrega como input reactivo de FSR; el resto de canales se ignoran en esta etapa.

### 6.2 Upscaler propio (completo)
- Consume `reactive`, `historyConfidence`, `detailBias`, `classId`.
- Modula: peso de acumulación, tightness del color-clamp, sharpen post, y ramas por clase
  (p.ej. tratamiento especial de ojos/cara).
- Aquí es donde el sistema de relevancia aporta todo su valor.

---

## 7. Encaje en la arquitectura (interfaz desacoplada)

La relevancia es parte de la **interfaz de inputs temporales**, agnóstica del upscaler:
```
TemporalInputs {
    color, depth, motionVectors, exposure,
    reactive,            // Nivel A (FSR3)
    relevanceRich,       // Nivel B (upscaler propio)  [opcional]
    objectId,            // [opcional, debug/lookup]
    jitter, resetHistory
}
```
- El motor produce los inputs; el adaptador de cada upscaler consume lo que soporta.
- Cambiar FSR -> upscaler propio no requiere rehacer la generación de relevancia.

---

## 8. Fases de implementación

- **F1 (con FSR3):** solo `reactive` (Nivel A), autorizada desde tags ECS. Opcional al inicio;
  FSR puede arrancar sin reactive mask.
- **F2 (upscaler propio):** buffer multicanal (Nivel B) + `classId`; tabla de parámetros por clase.
- **F3:** refinado por clase (clamp/sharpen específicos de ojos/cara), overrides por objeto,
  y edición en vivo desde el editor.

---

## 9. Riesgos / notas
- **MV skinned/blendshapes:** la relevancia no arregla motion vectors incorrectos; para
  characters/face los MV deben ser precisos (skinning + blendshapes) o habrá ghosting igual.
- **Reactive excesivo** => ruido/aliasing (se pierde la ventaja temporal). **Reactive insuficiente**
  => ghosting. Los valores de §4 son punto de partida, hay que tunealos con la escena real.
- **Estabilidad del buffer de relevancia:** si el propio buffer parpadea entre frames (p.ej.
  foliage con alpha), puede introducir inestabilidad; considerar suavizado temporal del canal.
- **Coste en RT:** arrastrar classId en el payload tiene coste; medir antes de activarlo por defecto.
- **Autorización:** muchos objetos => facilitar tagging masivo por archtype y herencia, no solo
  por objeto individual.