# Investigación: denoiser FFX DNSR de sombras (rt_bindless)

Estado: **parcialmente corregido**. El filtro espacial ya funciona; la acumulación temporal
sigue sin integrar historial. Este documento resume síntoma, metodología, datos medidos,
bugs corregidos, hipótesis descartadas y el checklist para cerrar el bug con RenderDoc.

## 1. Síntoma

- Las sombras RT (1 muestra/píxel, binarias) se ven con grano/ruido persistente.
- El usuario reportó que "se arregla" al minimizar/restaurar el editor un par de veces.
- El denoiser integrado es el port de **FidelityFX DNSR Shadows** (FFX SDK v1.1.4):
  `shadow_reproject` → `shadow_bitpack` (prepare) → `shadow_temporal` (tile classification)
  → `shadow_denoise` (3 pasadas à-trous, steps 1/2/4).

## 2. Metodología

Readback GPU objetivo (sin depender de percepción visual):
- `createStagingTexture` + `copyTexture` + `mapStagingTexture` sobre regiones/pantalla completa.
- Estadísticas por buffer: media, varianza, fracción de píxeles no-cero.
- Bufferes medidos: `m_VisBuffer` (visibilidad RT cruda), `m_Moments[0]`, `m_TileMeta`,
  `m_DepthHistory[0]`, `m_ReprojMap`, `m_DenoiseBuffer[0]`.
- Comparación arranque vs post-minimize/restore (ShowWindow SW_MINIMIZE/SW_RESTORE).
- Aislamiento de compilador: mismo target con Slang (`--slangHLSL`) vs DXC.

## 3. Datos medidos (pantalla completa, muestreo cada 4 px)

| frame | visMean | visNz | momMean | momNz | tileNz | depMean | depNz | repValid | denMean | denVar |
|-------|---------|-------|---------|-------|--------|---------|-------|----------|---------|--------|
| 120   | 0.3749  | 0.3749| 0.1442  | 0.1442| 0.925  | 18.46   | 0.767 | 0        | 0.1422  | 0.1203 |
| 3600  | 0.3749  | 0.3749| 0.1442  | 0.1442| 0.925  | 18.46   | 0.767 | 0        | 0.1422  | 0.1203 |

Lectura de los datos:
- `visNz == visMean` → la visibilidad cruda es **binaria** (0/1), 1 muestra RT. Normal.
- `momNz == momMean` → `moments.x` también es **binario**: el temporal **resetea el historial
  cada frame** (sample_count=1). Si acumulara, `moments.x` sería fraccionario y `momNz` ≈ fracción
  de geometría (~0.77), no 0.144.
- `tileNz ≈ 0.92` → el temporal **sí se ejecuta** y escribe TileMeta.
- `depNz ≈ 0.77`, `depMean ≈ 18.5` → el pase reproject **sí escribe** el depth history (lineal +Z).
- `repValid = 0` (canal Z de `m_ReprojMap`, validez del reproject custom) → la reproyección
  custom siempre marca inválido.
- `denMean`/`denVar` **constantes** frame a frame y `denMean (0.142) != visMean (0.375)` →
  la salida denoised no integra y no coincide con la media cruda.
- Centro de pantalla totalmente en sombra (vis=0): momentos/den 0 ahí es correcto.

Conclusión de los datos: el temporal corre pero **descarta el historial siempre**
(disoclusión perpetua), por lo que la salida es ruido de 1 muestra filtrado espacialmente.

## 4. Bugs corregidos (ya en el código)

1. **Filtro espacial à-trous era un no-op.**
   `ffx/ffx_denoiser_shadows_filter.hlsl`: el test de sky usaba umbral de *device depth*
   (`depth_neigh >= 1.0f`) sobre nuestro depth **lineal** (5–100 unidades) → todos los vecinos
   con peso 0. El SDK aplica ese test a device depth y linealiza después; el port había quitado
   la linealización pero conservado el umbral. Fix: quitar `>= 1.0f` (solo `<= 0.0f` = sky).
2. **Reproyección/disoclusión custom reemplazada por la del SDK.**
   `ffx/ffx_denoiser_shadows_tileclassification.hlsl`: en vez de consumir `reproj.xy/.z` del pase
   custom, ahora reproyecta desde posición world (`matViewToWorld`, `prevViewProj`, `clipToView`),
   calcula `history_uv`, y decide disoclusión con tolerancia de depth lineal
   `lerp(1e-2, 1e-1, pow(1-dot(viewDir,normal),8))`, adaptado a normales **view-space**
   (`viewDir = normalize(-viewPos)`). El SDK 1.1.4 no usa pase reproject separado.
3. **Packing de matrices**: `#pragma pack_matrix(row_major)` en `shadow_cb.h` (convención
   row-major/row-vector de Donut). Nota: bajo Slang el pragma puede no bastar; ver §6.
4. **Precisión de `m_ReprojMap`**: RGBA16 → **RGBA32_FLOAT** (el motion cuantizado a 1/32767
   no cabe en half cerca de ±1).
5. **Índice de pasada à-trous**: `shadow_denoise.hlsl` pasaba `pass=0` fijo; ahora
   `pass = f(stepsize)` (0/1/2).
6. **Sintaxis Slang**: `float const` / `uint const` → `const float` / `const uint` en
   `ffx_denoiser_shadows_tileclassification.hlsl` y `ffx_denoiser_shadows_filter.hlsl`
   (Slang rechaza const post-tipo; solo apareció al recompilar bajo Slang).

## 5. Hipótesis descartadas (con evidencia)

- **"Es convergencia temporal / se arregla con minimize"**: falso. El readback muestra
  moments binarios y varianza constante en TODOS los frames, también post-restore.
  `m_Rt` no es un render-pass registrado: su `BackBufferResizing` ni se llama en un restore.
- **Pre-warm / rebuild forzado / re-Init**: no cambian nada; el re-Init además provoca
  "volatile constant buffer LightingConstants before written". Descartados y revertidos.
- **Codegen de Slang**: compilar el target con **DXC** da resultados idénticos → no es Slang.
- **Caché de ShaderMake**: timestamps de los `.bin` posteriores a las fuentes → sí recompila.
- **Wiring de historial (Scratch/moments ping-pong)**: verificado correcto contra
  `sdk/src/components/denoiser/ffx_denoiser.cpp` (history = salida de filter-pass-0 del frame
  anterior; cadena temporal→buf0→pass0→buf1→pass1→buf2→pass2→buf0).
- **Layout de `misc`**: consistente C++↔HLSL (`.y` first-frame, `.z` sigma, `.w` acceptance).
- **Espacio de depth entre reproject y temporal**: ambos lineal +Z; consistente.

## 6. Causa raíz restante (abierta)

El temporal descarta el historial cada frame. Con la disoclusión estilo SDK, eso ocurre si:
`!reproj_in_range` (prevClip.w <= 0 o history_uv fuera [0,1]), o `previous_depth <= 0`, o
`depth_difference >= tolerance`. El depth history sí se escribe (depNz 0.77), así que lo
probable es **reproyección fuera de rango / prevClip.w <= 0**, es decir matrices o `clipToView`
mal consumidos en el shader (packing), o `history_uv` mal calculado.

Nota de packing: Donut sube matrices row-major y usa `mul(v,M)`; sin row-major efectivo el GPU
ve la traspuesta. `rt_bindless.hlsl` tiene el pragma y renderiza bien; los shaders de sombra
tienen el pragma en `shadow_cb.h` pero bajo Slang el flag global es
`-matrix-layout-column-major` (ShaderMake solo emite row-major con `--matrixRowMajor`).
Forzar `--matrixRowMajor` en el target no cambió el readback (pendiente de confirmar por qué).
**Este es el punto a cerrar con RenderDoc.**

## 7. Checklist RenderDoc (GUI) para cerrar el bug

Captura: `qrenderdoc` > File > Launch Application (`Donut-Samples\bin\editor.exe`, workdir
`Donut-Samples\bin`) > Capture Frame.

En el dispatch `shadow_temporal.hlsl main`:
1. cb0 `ShadowDenoiseConstants`: `misc` (4f), `clipToView` (4f), fila 3 de `prevViewProj` y de
   `matViewToWorld` (4f c/u). Verificar que `prevViewProj` ≈ viewProj actual (cámara estática)
   y que `clipToView.xy ≈ (1/xScale, 1/yScale)`.
2. SRV7 `t_PrevDepth` vs SRV5 `t_Depth` en el mismo píxel de geometría: ¿mismo orden de magnitud
   (lineal +Z)? ¿SRV7 cero?
3. SRV2 `t_PrevMoments`: ¿cero (historial no llega) o con valores?
4. UAV0 `u_Moments`: ¿binario 0/1 (resetea) o fraccionario (acumula)?

En el dispatch `shadow_reproject.hlsl main`:
5. `u_Reproj.z` (validez) y `u_DepthHistory` en ese píxel.
6. Si `u_Reproj.z = 0`: inspeccionar `prevClip.w` y `prevUV` (salida de rango ⇒ matrices/packing).

Con esos valores se decide el fix: corregir packing/flags, corregir `clipToView`, o corregir
el cálculo de `history_uv`/tolerancia.

## 8. Referencias

- SDK local: `C:\Users\Kuarzo\Downloads\FidelityFX-SDK-v1.1.4`
  - `sdk/src/components/denoiser/ffx_denoiser.cpp` (orden de pasadas, recursos, clears)
  - `sdk/include/FidelityFX/gpu/denoiser/ffx_denoiser_shadows_tileclassification.h`
    (`FFX_DNSR_Shadows_IsDisoccluded`, tolerancia, acumulación)
  - `sdk/include/FidelityFX/gpu/denoiser/ffx_denoiser_shadows_filter.h` (sky test, à-trous)
  - `samples/hybridshadows` (módulo de referencia Cauldron)
- Doc: https://gpuopen.com/manuals/fidelityfx_sdk/techniques/denoiser/
- Port en el repo: `Donut-Samples/examples/rt_bindless/`
  (`shadow_reproject.hlsl`, `shadow_bitpack.hlsl`, `shadow_temporal.hlsl`, `shadow_denoise.hlsl`,
  `shadow_cb.h`, `ffx/*.hlsl`, dispatch/bindings en `rt_bindless.cpp`).

## 9. Estado actual / recomendación

- Build estable con los fixes de §4; el filtro espacial ya reduce ruido, pero sin acumulación
  temporal el grano de 1 muestra persiste.
- Para cerrar: seguir §7 con RenderDoc y aplicar el fix de reproyección/packing resultante.
- Alternativa fiable si se prioriza imagen limpia ya: fallback al denoiser temporal + A-trous
  previo (anterior al port FFX), manteniendo FFX para el rework.