# ARWPack

소니 카메라가 기록한 ARW 파일을 더 작게 보관하고, 필요할 때 내장 미리보기와 메타데이터를 포함해 원래 파일의 바이트를 그대로 복원하는 실험용 도구입니다.

[English](README.md) · [세부 형식 설명](docs/FORMAT.md) · [복원 형식 요약](docs/FORMATS.md)

**먼저 `arwpack test`로 사진 한 장을 시험해 보세요.** 메모리에서 압축부터 복원, 원본과 대조까지 마친 뒤 권장 확장자와 절감량을 표시합니다. 파일을 쓰지 않으므로 어떤 형식을 쓸지 미리 아실 필요가 없습니다.

| 카메라의 기록 방식 | 보관 형식 | 사용할 때 |
|---|---|---|
| 소니 α7C II의 14비트 무손실 압축 L, 지원하는 타일 구조 | `.arwp` | 원래 ARW로 복원한 뒤 보정합니다. |
| 지원하는 소니 12·14비트 ARW2 스트립 구조 | `.arw2p` | 카메라가 기록한 압축 상태의 ARW로 복원합니다. |
| 위 α7C II 무손실 압축 L, LibRaw 기능을 켠 경우 | `.dng` | 별도 사본으로 보정하거나 편집 사항을 XMP로 관리합니다. |

ARW2P는 이미 손실 압축된 ARW 파일에 추가 손실을 주지 않습니다. 촬영할 때 카메라가 버린 정보까지 복원하지는 못합니다.

## 리눅스에서 빌드하기

C++20 컴파일러, CMake 3.18 이상, pkg-config, libjxl, libzstd, OpenSSL의 libcrypto, zlib 1.2.9 이상과 해당 개발 헤더를 준비해 주세요. 기본 설정에서는 DNG 지원에 LibRaw, 자동 시험에 Python 3.9 이상이 필요합니다.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
./build/arwpack --help
```

첫 명령에 `-DARWPACK_DNG=OFF`를 붙이면 LibRaw 없이 두 압축 형식을 사용할 수 있습니다. `-DBUILD_TESTING=OFF`를 붙이면 시험 프로그램과 Python 의존성을 생략합니다.

## 카메라 없이 시험하기

기본 빌드에는 시험용 파일 생성기가 들어 있습니다. 아래 명령은 합성 패턴을 컴퓨터에서 직접 만들고 압축한 뒤 복원합니다. 실제 사진이나 촬영 정보가 필요하지 않습니다. 같은 이름의 출력 파일이 없는 곳에서 실행해 주세요.

```sh
./build/arwpack_fixture synthetic.ARW
./build/arwpack pack synthetic.ARW shot.arwp
./build/arwpack verify shot.arwp synthetic.ARW
./build/arwpack unpack shot.arwp recovered.ARW
cmp synthetic.ARW recovered.ARW
```

복원이 정확하면 `cmp`가 아무 메시지 없이 끝납니다. 리눅스 빌드에서 합성 파일은 38,562,465바이트에서 30,852,091바이트로 줄었습니다. 코덱 검사에 쓰는 합성 TIFF이므로 실제 카메라 사진의 예상 절감률과는 차이가 있습니다.

## 사진 한 장 압축하기

```sh
./build/arwpack test "사진.ARW"
```

결과에 `.arwp`가 표시되면 아래와 같이 실행합니다.

```sh
./build/arwpack pack "사진.ARW" "보관.arwp"
./build/arwpack verify "보관.arwp" "사진.ARW"
./build/arwpack unpack "보관.arwp" "복원.ARW"
cmp "사진.ARW" "복원.ARW"
```

결과가 `.arw2p`이면 다음과 같이 실행합니다.

```sh
./build/arwpack pack "사진.ARW" "보관.arw2p"
./build/arwpack verify "보관.arw2p" "사진.ARW"
./build/arwpack unpack "보관.arw2p" "복원.ARW"
```

- `verify`에 원본을 지정하면 전체 바이트를 대조합니다. 생략하면 복원한 파일과 압축본에 기록된 원본 SHA-256을 대조합니다.
- `pack`과 `dng`는 복원한 파일이 원본과 같고 실제 크기도 줄었을 때만 결과를 저장합니다.
- 임시 파일을 쓴 뒤 다시 읽어서 확인하고 하드 링크로 저장을 마칩니다. 하드 링크를 지원하는 로컬 파일시스템을 이용해 주세요. 이미 있는 파일은 덮어쓰지 않습니다.
- 무손실 L 입력에 한해 압축·시험 명령 마지막에 `--max`를 붙이면 내장 JPEG의 압축에 더 많은 시간을 들입니다.
- 파일 상한은 128 MiB입니다. 확장자가 같더라도 내부 구조가 다르면 지원하지 않을 수 있습니다.

## 보정용 DNG 만들기

```sh
./build/arwpack dng-test "사진.ARW"
./build/arwpack dng "사진.ARW" "보관.dng"
./build/arwpack verify "보관.dng" "사진.ARW"
./build/arwpack unpack "보관.dng" "복원.ARW"
```

이 프로그램이 만든 DNG에 한해 원래 ARW를 복원할 수 있습니다. 보정 앱이 DNG를 다시 저장하거나 메타데이터를 지우면 복원 정보가 사라질 수 있으니, 보정은 별도 사본에서 진행해 주세요. 색상과 렌즈 보정 결과는 프로그램에 따라 달라질 수 있습니다.

## 오래 보관하려면

원본을 다른 디스크에도 두고 소스와 실행 가능한 빌드를 함께 보관하시길 권합니다. 파일명, 파일시스템 권한, 수정 시각, 외부 XMP와 카탈로그는 따로 관리해 주세요. 압축본에는 위치 정보 등 비공개 촬영 정보가 남을 수 있고 암호화 기능은 없습니다.

`.arw2p`에는 [독립적인 Python 복원기](tools/arw2ref.py)도 있습니다. 표준 라이브러리만 사용하며 C++ 버전보다 느립니다.

```sh
python3 -IB tools/arw2ref.py "보관.arw2p"
python3 -IB tools/arw2ref.py "보관.arw2p" "복원.ARW"
```

자동 시험은 합성 데이터로 타일 구조와 세 가지 스트립 구조를 확인합니다. DNG 변환의 전체 과정은 지원 카메라의 파일을 가지고 `dng-test`로 확인해 주세요.
