# DX12Phong — лабораторные работы 1–4

Учебный проект по компьютерной графике на DirectX 12. В одном приложении собраны четыре лабораторные работы; переключение между ними выполняется клавишами `1–4`.

## Лабораторные работы

### ЛР1 — Textures

Реализованы загрузка OBJ/MTL и текстур, UV-координаты, tiling и анимация текстурных координат.

### ЛР2 — Deferred Rendering

Реализованы G-Buffer, geometry pass, lighting pass, Directional Light, Point Light, Spot Light и сцена Sponza.

### ЛР3 — Normal Mapping, Displacement и Tessellation

Реализованы normal mapping, displacement mapping, hardware tessellation, displacement в Domain Shader и изменение tessellation factor в зависимости от расстояния до камеры.

### ЛР4 — CG Optimizations

Реализованы сцена из 2500 объектов, AABB, Frustum Culling, Octree и счётчик видимых объектов.

## Управление

- `1` — ЛР1
- `2` — ЛР2
- `3` — ЛР3
- `4` — ЛР4
- `W`, `A`, `S`, `D` — движение камеры
- `Q`, `E` — движение камеры вниз/вверх
- правая кнопка мыши — поворот камеры
- `Esc` — выход

В ЛР4:

- `F` — включить/выключить Frustum Culling
- `O` — включить/выключить Octree

## Сборка

Требования:

- Windows 10/11;
- Visual Studio 2022;
- Desktop development with C++;
- Windows 10/11 SDK;
- конфигурация `x64`.

Откройте `Lab4.sln` в Visual Studio и соберите проект.

## Ассеты

Ассеты для ЛР1, ЛР3 и ЛР4 находятся внутри репозитория.

Для ЛР2 используется Sponza. Из-за размера полный набор Sponza не хранится в репозитории. Нужно указать переменную окружения `CG_ASSET_ROOT`, содержащую путь к каталогу, где находятся:

```text
Sponza.obj
Sponza.mtl
textures/
```

В Visual Studio переменную можно задать через `Project Properties → Debugging → Environment`, например:

```text
CG_ASSET_ROOT=D:\CG_Assets
```

При первом запуске Sponza создаётся локальный mesh-cache. Файлы `*.cgcache` не добавляются в Git.

## Структура проекта

```text
Lab4/
├── Assets/       # загрузка OBJ, MTL и изображений
├── Core/         # окно, input, приложение, DirectX helpers
├── Models/       # локальные модели лабораторных
├── Rendering/    # G-Buffer, deferred renderer, сцены
├── Scene/        # Frustum Culling, Octree, управление объектами
└── Shaders/      # HLSL
```
