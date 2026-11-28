# Лабораторная работа Terrain

Ландшафт по 16-битным тайлам, сгенерированным WGEN, с выбором LOD через квадродерево и frustum culling. Юбки скрывают щели между участками.

## Сборка и запуск

Windows, Visual Studio с C++ Desktop, MSVC v143, Windows SDK и DirectX 12. Откройте `Lab4.sln`, соберите Debug или Release для x64 и запустите программу из папки `Terrain_Lab`:

```powershell
.\x64\Release\CG_Labs_1_4.exe
```

Приложение открывает первую сцену; нажмите **8**, чтобы открыть Terrain. Камера: WASD, Q/E и правая кнопка мыши. L — адаптивный LOD, F — frustum culling, V — цвета LOD. В этой папке включены ресурсы для первой сцены и Terrain; исходники других сцен сохранены для сборки, но их дополнительные ресурсы в комплект лабораторной Terrain не входят.

## Основные файлы

- `Lab4/Rendering/TerrainScene.cpp` и `.h` — загрузка карт, сетка и выбор участков.
- `Lab4/Shaders/TerrainScene.hlsl` — шейдеры рельефа.
- `Lab4/Scene/FrustumCuller.cpp` — проверка ограничивающих коробок.
- `Lab4/Assets/Terrain/Heightmaps` — четыре 16-битных PNG с общими границами.
- `Lab4/Assets/Terrain/GeneratorProject` — проект WGEN и его лицензия.

Исходные карты экспортированы в WGEN 0.6.0: сетка 3×2, включено seamless; используются первые два столбца. Каждый тайл 1024×1024, общая карта 2047×2047.
