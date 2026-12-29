# Dolphin previews

[한국어](#한국어) · [ARWPack](../README.md)

The optional Qt 6 viewer opens the embedded JPEG in local `.arwp` and legacy `.arw2p` files. The same executable supplies thumbnails to Dolphin through a freedesktop thumbnailer. No RAW copy is created. Use `arwpack verify` for a full integrity check.

## Install

From the repository root, install the [CLI build dependencies](../README.md#build-on-linux), Qt 6 Widgets development files, `shared-mime-info` and `desktop-file-utils`. Use a KDE Frameworks 6 version that supports external thumbnailers.

```sh
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release \
  -DARWPACK_LINUX_PREVIEW=ON -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build build-linux --parallel 2
ctest --test-dir build-linux --output-on-failure
cmake --install build-linux
update-mime-database "$HOME/.local/share/mime"
update-desktop-database "$HOME/.local/share/applications"
```

The install prefix is recorded at configure time. Keep `arwpack` and `arwpack-preview` together in its `bin` directory. Use `-DARWPACK_DNG=OFF` if building without LibRaw.

Reopen Dolphin and enable previews. If the icons remain generic, check **ARWPack archive** in the preview settings. Choose **Open With → ARWPack Preview** to open an image. Space or Esc closes the viewer. The installer leaves keyboard shortcuts and existing default applications alone.

```sh
"$HOME/.local/bin/arwpack-preview" shot.arwp
```

The desktop may cache thumbnails. The helper writes only to the thumbnail path requested by the desktop.

## 한국어

Dolphin에서 `.arwp`와 기존 `.arw2p`의 썸네일을 보고, 더블클릭으로 카메라에 내장된 JPEG를 열 수 있습니다. RAW 파일을 따로 만들지 않습니다. 원본 복원 검사는 `arwpack verify`로 실행하세요.

[기본 빌드 환경](../README.ko.md#리눅스에서-빌드하기)에 Qt 6 Widgets 개발 파일, `shared-mime-info`, `desktop-file-utils`를 설치한 뒤 저장소 최상위 폴더에서 위 [설치 명령](#install)을 실행하세요. 외부 썸네일 생성을 지원하는 KDE Frameworks 6 환경이 필요합니다.

Dolphin을 다시 열고 미리보기를 켜세요. 썸네일이 보이지 않으면 미리보기 설정에서 **ARWPack 압축 사진**을 확인하세요. 더블클릭으로 다른 앱이 열리면 **다음으로 열기 → ARWPack 미리보기**를 선택하세요. 뷰어에서 스페이스바나 Esc를 누르면 닫힙니다.

설치 과정에서 단축키나 기존 기본 앱 설정을 바꾸지 않습니다. 데스크톱 환경이 썸네일을 캐시에 보관할 수 있습니다.
