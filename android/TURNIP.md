# Driver Mesa Turnip (Adreno 650) no Moto G100

O Moto G100 usa o Snapdragon 870 com GPU **Adreno 650**. Em vez do driver Vulkan proprietário do sistema, o build Android com Vulkan pode carregar um driver **Mesa Turnip** em espaço de usuário, **sem root**.

## 1. Baixar o driver Turnip

Baixe uma release compatível com **Adreno 6xx / Adreno 650** (por exemplo, builds Mesa Turnip para `adrenotools`, como as publicadas pela comunidade K11MCH1 / Weab-chan):

- O pacote geralmente vem como um arquivo `.zip` (ex.: `mesa-turnip-adreno-6xx.zip`).
- Dentro dele, o binário Vulkan costuma se chamar `vulkan.adreno.so` (ou `vulkan.ad06xx.so`).

Extraia o arquivo `.so` se quiser enviar a biblioteca diretamente:

```bash
unzip -l mesa-turnip-adreno-6xx.zip
unzip mesa-turnip-adreno-6xx.zip vulkan.adreno.so -d /tmp/turnip
```

## 2. Enviar para o Moto G100

Com a depuração USB ativa e o app instalado pelo menos uma vez, crie a pasta `drivers/` no diretório externo do app e envie o `.so`:

```bash
adb shell mkdir -p /sdcard/Android/data/org.recomp3ds.mm3d/files/drivers/
adb push /tmp/turnip/vulkan.adreno.so /sdcard/Android/data/org.recomp3ds.mm3d/files/drivers/
```

Verifique se o arquivo está no lugar:

```bash
adb shell ls -l /sdcard/Android/data/org.recomp3ds.mm3d/files/drivers/
```

> Dica: esse caminho (`/sdcard/Android/data/org.recomp3ds.mm3d/files/drivers/`) pertence ao próprio app, então pode ser acessado via `adb push` sem root.

## 3. Como o carregamento funciona sem root

Quando o APK é compilado com `RECOMP_VULKAN=ON` e `libadrenotools` está presente em `external/libadrenotools`, o CMake ativa `RECOMP_USE_VOLK` e `HAVE_ADRENOTOOLS` no alvo `main`.

Em tempo de execução, a cadeia é:

1. **`turnip_loader` (`turnip_loader.cpp`)**: recebe o diretório (`driver_dir`), o nome da biblioteca (`driver_lib_name`) e um diretório temporário gravável (`tmp_lib_dir`).
2. **`libadrenotools`**: chama `adrenotools_open_libvulkan(..., ADRENOTOOLS_DRIVER_CUSTOM, ...)` para abrir o `vulkan.adreno.so` do Turnip em memória e redirecionar o carregamento Vulkan dentro do processo do app — sem modificar `/vendor/lib64/` e sem precisar de root.
3. **Fallback automático**: se o driver customizado não for informado ou falhar ao abrir, `turnip_loader` registra o erro no logcat (tag `turnip_loader`) e cai automaticamente para a `libvulkan.so` do sistema.
4. **`volk`**: em vez de linkar diretamente contra símbolos estáticos de `libvulkan.so`, o runtime resolve o ponteiro `vkGetInstanceProcAddr` retornado por `turnip_load_vulkan()` e inicializa todas as funções Vulkan dinamicamente.

Para conferir qual driver foi carregado no dispositivo:

```bash
adb logcat -s turnip_loader
```

A mensagem esperada é `Loaded Vulkan driver: turnip:vulkan.adreno.so` (ou `Loaded Vulkan driver: libvulkan.so` em caso de fallback).
