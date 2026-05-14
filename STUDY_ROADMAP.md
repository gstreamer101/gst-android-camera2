gst-ahc2 학습 로드맵 — 멀티미디어/카메라/프레임워크 직무 방향
================================================================

이 문서는 `gst-ahc2` 프로젝트를 출발점으로, 채용공고에 자주 등장하는
**Weston/Wayland, OpenMAX, Codec2.0, DRM/KMS, Camera 2.0(HAL3), AIDL, HIDL**
경험을 어떻게 쌓아갈지 정리한 노트다. 이 문서의 후반부에는 차기 작업인
**`ahc2enc` (AMediaCodec NDK 기반 인코더 element)** 의 설계 스케치도 포함한다.


1. 현재 프로젝트가 이미 커버하는 영역
-------------------------------------

`gst-ahc2`는 다음을 이미 다루고 있다:

- **Android Camera2 NDK** 직접 호출 (`<camera/NdkCameraDevice.h>`)
- **AHardwareBuffer + EGLImage** 기반 zero-copy GL 미리보기
- **`GstBufferPool` / `GstAllocator`** 커스텀 구현 (`GstAhc2HwbPool`, `GstAhc2HwbAllocator`)
- **GstContext 기반 surface-bypass 프로토콜** — `ahc2src` ↔ `ahc2sink` 간
  surface를 공유해 진짜 zero-copy 캡쳐 경로 구성
- GStreamer element 작성 (`GstPushSrc`, `GstVideoSink`)

이 자산은 다음 단계 학습의 토대가 된다. 새로 만들 element들도 같은 디자인
패턴(zero-copy, dma-buf/HardwareBuffer 풀, surface 공유)을 재사용한다.


2. 채용공고 키워드별 확장 방향
-------------------------------

### 2.1 Codec2.0 (최우선, 가성비 최고)

Android에서 OpenMAX IL을 대체한 미디어 컴포넌트 프레임워크. 앱/네이티브
입장의 표면은 **MediaCodec NDK (`AMediaCodec`)**.

- 새 element **`ahc2enc`** 작성: NDK `AMediaCodec`으로 H.264 인코딩
- 입력: NV12 `AHardwareBuffer` 또는 `video/x-raw(memory:GLMemory)`
- 출력: `video/x-h264` → `h264parse ! mp4mux ! filesink`
- 학습 포인트: Codec2 BufferQueue, surface 입력 모드, 색공간/스트라이드 협상,
  CSD(SPS/PPS), bitrate control
- **upstream 현황** (§6 참고): NDK 백엔드는 2023-11 머지됨. 단 ByteBuffer 모드만.
  surface input zero-copy / AHardwareBuffer / Camera2 통합은 미구현 — 우리 빈자리
- 설계 상세는 본 문서 **§10 ahc2enc 설계 스케치** 참고

### 2.2 AIDL

- 캡쳐 경로를 별도 service 프로세스로 분리
- `ICameraStream.aidl` 정의 → `HardwareBuffer` parcelable로 프레임 전달
- Stable AIDL + `vintf-stability`로 HAL 스타일에 근접
- 학습 포인트: binder IPC, parcelable, file descriptor 전달, 프로세스 간 dma-buf 공유

### 2.3 HIDL

신규 코드 거의 없음 (Android 12 이후 deprecated). 학습은 **비교 위주**로:
AOSP `hardware/interfaces/camera/provider/2.4/` 같은 HIDL Camera HAL을
읽고, 동일 인터페이스를 AIDL로 재작성. 직접 HIDL service 작성은 ROI 낮음.

### 2.4 Camera 2.0 (Camera HAL3)

채용공고의 "Camera 2.0"은 보통 **HAL3 vendor side**를 의미한다.
NDK Camera2는 그 위의 클라이언트일 뿐.

- (가벼움) AOSP `external_camera_provider` 코드 읽고 cuttlefish/emulator에서
  USB UVC 카메라를 가상 Android camera로 노출
- (무거움) V4L2 백엔드로 가짜 Camera HAL3 모듈 작성 — AOSP 빌드 환경 필요

### 2.5 Wayland/Weston + DRM/KMS

Android만으로는 못 얻는 경험. **`gst-linux-camera` 형제 프로젝트**로
같은 디자인을 Linux에 옮기는 게 최선.

- 소스: V4L2 (`v4l2src`) 또는 libcamera (`libcamerasrc`)
- 풀: `GstDmaBufAllocator` + V4L2 dma-buf export
- 싱크:
  - **Wayland**: `wl_display` 클라이언트 + `zwp_linux_dmabuf_v1` 프로토콜
  - **DRM/KMS**: `drmModeAddFB2WithModifiers` + atomic commit으로 overlay plane 직접 스캐너웃
- Yocto/Buildroot로 RPi4 / i.MX8 등에 올리면 임베디드 경력 완성

### 2.6 OpenMAX IL

우선순위 낮음. 신규 SoC에는 거의 없음. 학습용이라면 `gstreamer-omx`
코드를 읽고 한두 컴포넌트만 wrapping해보는 정도. Codec2 끝낸 뒤에.

### 권장 우선순위 (3~6개월 로드맵)

| 순서 | 작업 | 키워드 |
|---|---|---|
| 1 | `ahc2enc` (AMediaCodec NDK 인코더 element) + mp4 녹화 | **Codec2.0**, MediaCodec |
| 2 | 캡쳐 service 분리 + AIDL로 HardwareBuffer 전달 | **AIDL**, binder, dma-buf IPC |
| 3 | `gst-linux-camera` 패럴럴 레포: V4L2 + dma-buf + waylandsink/kmssink 미니 구현 | **Wayland/Weston**, **DRM/KMS** |
| 4 | AOSP에서 external_camera HAL3 분석 | **Camera HAL3** |
| 5 | (선택) gstreamer-omx 한 컴포넌트 분석 | OpenMAX IL |


3. 왜 코덱이 필요한가 — 숫자로
-------------------------------

`ahc2src`가 뽑는 raw NV12 1080p30:

```
1920 × 1080 × 1.5 byte/pixel × 30 fps
≈ 93 MB/s  ≈  750 Mbps
1분 녹화 = 5.6 GB
```

같은 영상을 H.264 1080p30 @ 5 Mbps:

```
5 Mbps ÷ 8 = 625 KB/s
1분 = 약 37 MB
```

**약 150배 압축.** 코덱 없으면 디스크/네트워크/메모리 어느 것도 못 버틴다.
이게 codec 직무가 채용공고에 흔한 이유다.


4. `ahc2src + 인코더`로 할 수 있는 것
--------------------------------------

### 4.1 녹화
```
ahc2src ! amcvideoenc-... ! h264parse ! mp4mux ! filesink location=/sdcard/clip.mp4
```
카메라 앱의 동영상 녹화. MediaRecorder가 안에서 같은 일을 한다.

### 4.2 라이브 스트리밍
```
ahc2src ! ENC ! h264parse ! rtspclientsink location=rtsp://server/live
ahc2src ! ENC ! h264parse ! flvmux ! rtmpsink location=rtmp://...
ahc2src ! ENC ! rtph264pay ! udpsink host=... port=...
```
IP 카메라, 드론, 화상회의, 라이브 방송, 블랙박스 클라우드 업로드.

### 4.3 원격 AI 추론 입력
드론에서 raw 1080p는 무선 못 보내지만, H.264 5 Mbps는 가능 → 지상국에서
디코드 후 추론. edge AI / robotics 표준 패턴.

### 4.4 미리보기 + 녹화 동시 (tee)
```
                              ┌─ tee ─ glimagesink   (실시간 미리보기, zero-copy)
ahc2src ─ tee ─┤
                              └─ ENC ! mp4mux ! filesink   (녹화)
```
카메라 앱의 표준 토폴로지. 이 프로젝트의 zero-copy 설계가 빛나는 지점.

### 4.5 HLS/DASH 분할 저장
```
ahc2src ! ENC ! h264parse ! hlssink2 location=segment_%05d.ts
```
CCTV 분할 녹화, OTT origin.

### 4.6 지금 당장 시도할 수 있는 데모 시나리오 (Tier 별)

`androidmedia` 는 이 프로젝트에 **이미 링크되어 있음** (§5.2). element 명만
호출하면 동작. 새 element 작성 전에 다음 시나리오를 먼저 손에 익히면
코덱 학습 + 데모 가치 둘 다 잡힌다.

**Tier 1 — 파이프라인 한 줄 + UI 버튼 한 개**

| ID | 시나리오 | 핵심 학습 |
|---|---|---|
| S1 | 녹화 버튼 → mp4 저장 | pipeline lifecycle, **EOS → moov 작성** |
| S2 | 미리보기 + 녹화 동시 (`tee`) | tee/queue, 두 분기 caps 협상 — 카메라 앱의 표준 구조 |
| S3 | JPEG 스냅샷 | 정지 이미지 vs 동영상, JPEG (codec 토대) |

```
# S1: 녹화 버튼
ahc2src ! videoconvert ! amcvideoenc-c2qtiavcencoder bitrate=5000000 \
        ! h264parse ! mp4mux ! filesink location=/sdcard/Movies/clip.mp4

# S2: 미리보기 + 녹화 동시 (카메라 앱 표준 토폴로지)
ahc2src ! tee name=t \
  t. ! queue ! glimagesink \
  t. ! queue ! videoconvert ! amcvideoenc-... ! h264parse ! mp4mux ! filesink ...

# S3: JPEG 스냅샷
ahc2src ! videoconvert ! jpegenc snapshot=true ! filesink location=/sdcard/Pictures/snap.jpg
```

**Tier 2 — 좀 더 야심찬 것 (수십 줄 코드)**

| ID | 시나리오 | 핵심 학습 |
|---|---|---|
| S4 | 자동 분할 녹화 (`splitmuxsink`) | fragmented muxing, 비정상 종료 시 데이터 보존 (블랙박스/CCTV 패턴) |
| S5 | RTP/UDP 송출 → PC 에서 보기 | IP 카메라 본질, RTP payloading, low-latency streaming |
| S6 | HLS 분할 segment | HLS, MPEG-TS, segmented streaming |
| S7 | 녹화 인디케이터 (UI) | 학습 가치 X, 데모 완성도 ↑ |

```
# S4: 1분마다 자동 분할
ahc2src ! videoconvert ! amcvideoenc-... ! h264parse \
        ! splitmuxsink max-size-time=60000000000 location=/sdcard/clips/clip_%05d.mp4

# S5: UDP/RTP 송출 (Android)
ahc2src ! videoconvert ! amcvideoenc-... bitrate=2000000 \
        ! rtph264pay config-interval=1 ! udpsink host=<PC IP> port=5000

# S5: PC 수신
gst-launch-1.0 udpsrc port=5000 caps="application/x-rtp,encoding-name=H264,payload=96" \
  ! rtph264depay ! avdec_h264 ! autovideosink

# S6: HLS 분할
ahc2src ! videoconvert ! amcvideoenc-... ! h264parse \
        ! hlssink2 target-duration=10 location=/sdcard/CCTV/seg_%05d.ts \
          playlist-location=/sdcard/CCTV/playlist.m3u8
```

**Tier 3 — 통합/고급 (수백 줄, 진짜 앱 형태)**

| ID | 시나리오 | 핵심 학습 |
|---|---|---|
| S8 | 설정 화면 — 해상도/비트레이트/코덱 선택 | 런타임 property, **dynamic bitrate** |
| S9 | RTMP 송출 (유튜브/트위치 라이브) | live streaming, RTMP, OTT 송출 경로 |
| S10 | 4-way tee (preview + 녹화 + 스냅샷 + 송출) | 다중 sink 클럭/지연 동기화 |

```
# S9: RTMP push
ahc2src ! videoconvert ! amcvideoenc-... ! h264parse ! flvmux \
        ! rtmpsink location=rtmp://a.rtmp.youtube.com/live2/<stream-key>
```

**권장 진행 순서**: **S1 → S2 → S3 → S4 → S5**. S1+S2 만으로도 코덱 학습 +
채용 어필의 토대 완성. S8 이후는 직무 어필 강화 단계.

**디바이스의 인코더 이름 확인 방법** (실 디바이스마다 다름):

```c
GList *factories = gst_element_factory_list_get_elements(
    GST_ELEMENT_FACTORY_TYPE_ENCODER | GST_ELEMENT_FACTORY_TYPE_MEDIA_VIDEO,
    GST_RANK_NONE);
for (GList *l = factories; l; l = l->next) {
    GstElementFactory *f = GST_ELEMENT_FACTORY(l->data);
    GST_INFO("encoder: %s", gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(f)));
}
gst_plugin_feature_list_free(factories);
```
또는 추상적으로 `encodebin profile="..."` 사용해서 디바이스 의존 제거.


5. 인코더 element 옵션 — `amcvideoenc` vs `ahc2enc`
----------------------------------------------------

### 5.1 upstream `amcvideoenc` (이미 존재)

- gst-plugins-bad의 `androidmedia` 플러그인 안에 있음
- 정확한 이름은 `amcvideoenc-<codec-id>` — `MediaCodecList`를 쿼리해
  디바이스마다 동적으로 등록됨
  - 예: `amcvideoenc-c2qtiavcencoder`, `amcvideoenc-omxgooglehavch264enc`
- **Java MediaCodec을 JNI로 감싼 구현** (legacy 패턴)

### 5.2 이 프로젝트에 붙이는 법 — **이미 붙어 있음**

GStreamer Android SDK 1.26.1 의 `plugins.mk` 를 확인하면
`GSTREAMER_PLUGINS_CODECS` 안에 이미 `androidmedia` 가 들어있다:

```
GSTREAMER_PLUGINS_CODECS := ... openjpeg spandsp sbc zbar rsvg svtav1 x265
                            androidmedia cdg claxon dav1d ...
```

현재 `app/src/main/jni/Android.mk`:
```makefile
GSTREAMER_PLUGINS := $(GSTREAMER_PLUGINS_CORE) \
                     $(GSTREAMER_PLUGINS_PLAYBACK) \
                     $(GSTREAMER_PLUGINS_CODECS) \   ← 이 안에 androidmedia 포함
                     opengl
```

→ **별도 추가 작업 불필요.** `amcvideoenc-*` / `amcviddec-*` element 들이 이미
런타임에 등록되며, NDK 백엔드(`gstamc-codec-ndk.c`)가 이미 `libgstandroidmedia.a`
에 컴파일되어 `libgstreamer_android.so` 로 링크됨.

`nm` 으로 prebuilt static lib 심볼 확인 결과:
```
T gst_amc_codec_new
T gst_amc_codec_configure
T gst_amc_codec_start / stop / flush
T gst_amc_codec_queue_input_buffer / dequeue_input_buffer
T gst_amc_codec_dequeue_output_buffer / get_output_buffer
... (전체 vtable API)
```

즉 **이 프로젝트 안에서 다음 두 방식이 즉시 가능**:

- **방식 1 (블랙박스)** — pipeline 에 `amcvideoenc-...` element 명으로 호출.
  코드 0줄. 데모 시나리오 (§4.6) 가 다 여기 해당
- **방식 2 (내부 API 직접 호출)** — `gstamc-codec.h` 등 헤더를 GStreamer 소스
  트리(`/home/kimrihyeon/gstreamer/subprojects/gst-plugins-bad/sys/androidmedia/`)
  에서 우리 프로젝트로 복사 후 `gst_amc_codec_*` 직접 호출. 심볼은 이미
  링크되어 있으므로 빌드 통과. **Option A2** (§10.0) 에 해당

caps 호환성 (방식 1):
- NV12 software 경로 → `amcvideoenc`가 `video/x-raw,format=NV12` 받음 → 바로 붙음 (단, ByteBuffer 입력 → memcpy 1회 발생)
- GLMemory zero-copy 경로 → 직접 못 받음. `gldownload ! videoconvert` 필요. **zero-copy 깨짐**

> **주의** — 방식 2 의 `gst_amc_codec_*` 는 GStreamer **internal API** 라 공식
> ABI 안정성 보장이 없음. GStreamer 버전 올릴 때 헤더가 변경되면 우리 코드도
> 같이 수정해야 함. 학습 용도로는 충분.

### 5.3 `ahc2src ↔ ahc2enc` = `ahcsrc ↔ amcvideoenc` 의 NDK 버전

| 레이어 | 카메라 쪽 | 인코더 쪽 |
|---|---|---|
| Java API + JNI 래핑 (legacy) | `ahcsrc` (Camera1 Java) | `amcvideoenc` (MediaCodec Java) |
| **NDK 직결 (모던)** | **`ahc2src` (완료)** | **`ahc2enc` (TODO)** |

`ahcsrc`를 NDK로 다시 짜서 `ahc2src`를 만든 이유 = `amcvideoenc`를 NDK로
다시 짤 이유. **동일한 동기, 동일한 설계 패턴.**

### 5.4 직접 짜는 게 의미 있는 이유

| 항목 | upstream `amcvideoenc` | 직접 짜는 `ahc2enc` |
|---|---|---|
| 호출 방식 | Java MediaCodec (JNI) | **NDK `AMediaCodec` 직접** |
| AHardwareBuffer 입력 | 지원 안 함 | **AHardwareBuffer 풀과 직결** |
| 카메라와 surface 공유 | 별도 surface | **GstContext로 surface 공유 (surface-bypass 패턴)** |
| Codec2 BufferQueue 이해 | 추상화 뒤에 가려짐 | **직접 다룸 = 채용공고 키워드 그대로** |
| 학습 가치 | 사용자 입장 | **프레임워크 엔지니어 입장** |

### 5.5 "Codec2"의 정확한 레이어 위치

```
앱 / GStreamer element
     │
     ▼
NDK AMediaCodec  ← ahc2enc가 부를 곳
     │   (binder IPC)
     ▼
Codec2 client lib (libcodec2_client)
     │
     ▼
Codec2 HAL service (vendor)   ← C2Component 구현체
     │
     ▼
실제 VPU 하드웨어
```

- NDK까지 가면 → Codec2의 **BufferQueue, work-item, CSD, surface input** 모델을 사용자 입장에서 다 다루게 됨. **채용 요구의 90%는 여기서 충족.**
- HAL까지 가면 → C2Component를 직접 구현. AOSP 빌드 필요. SoC 벤더 시니어 레벨.


6. 업스트림 동향 — GStreamer MR #4115 (이미 머지된 NDK 백엔드)
---------------------------------------------------------------

`androidmedia` 플러그인의 NDK 백엔드는 **이미 upstream main 에 머지되어 있다**.
초기 가정 (디코더+렌더만, 미머지) 은 부정확했다. 로컬 트리
(`/home/kimrihyeon/gstreamer`) 직접 분석으로 확인한 사실로 갱신한다.

### 6.1 사실 (확인된 정보)

- **커밋**: `facb000afe` "androidmedia: add NDK implementation of Android MediaCodec"
- **머지일**: 2023-11-12
- **저자**: Ratchanan Srirattanamet (UBports / libhybris 컨텍스트)
- **MR**: gstreamer/gstreamer #4115 (Part-of)
- **동기**: Java↔native 호출 오버헤드 감소 + libhybris 기반 GNU/Linux 에서도
  같은 코드 공유 (Android driver on desktop Linux)

### 6.2 머지된 내용 — 무엇이 들어왔나

**파일 구조** (gst-plugins-bad/sys/androidmedia/):

```
gstamc-codec.h/c           ← 추상 인터페이스 (GstAmcCodecVTable)
gstamc-format.h/c          ← format 변환 공통
gstamc-codeclist.h
gstamc-constants.h
gstamc-utils.h/c
gstamcvideoenc.c (1823줄)  ← 인코더 element (백엔드-중립)
gstamcvideodec.c (2519줄)  ← 디코더 element (백엔드-중립)
gstamcaudiodec.c           ← 오디오 디코더 element
jni/gstamc-jni.c           ← 기존 Java MediaCodec via JNI 백엔드
ndk/gstamc-codec-ndk.c (584줄)   ← 새 NDK 백엔드
ndk/gstamc-format-ndk.c (310줄)
ndk/gstamc-internal-ndk.h
ndk/gstamc-ndk.h
```

**핵심 설계**:
- `GstAmcCodecVTable` (gstamc-codec.h) 로 JNI/NDK 백엔드를 vtable 추상화
- **양방향 지원** — 디코더/인코더 모두. `gst_amc_codec_new(name, is_encoder, ...)`
- NDK API 로드 방식: `dlopen("libmediandk.so", RTLD_NOW)` 로 런타임 로드 →
  컴파일 시 NDK 헤더 불필요, 런타임 API level 호환성 확보
- 인코더 element 코드 (`gstamcvideoenc.c`) 는 변경 없이 vtable 호출 →
  JNI/NDK 어느 백엔드로든 동작

**vtable 메서드** (확인된 항목):
```
create / free / configure / start / stop / flush / release
dequeue_input_buffer / get_input_buffer / queue_input_buffer
dequeue_output_buffer / get_output_buffer / release_output_buffer
get_output_format / new_surface_texture
request_key_frame / have_dynamic_bitrate / set_dynamic_bitrate   (인코더용)
```

### 6.3 머지되지 않은 것 — 우리의 빈자리

androidmedia 트리 전체를 grep 한 결과, 다음이 **여전히 부재**:

- **`AMediaCodec_createInputSurface`** — vtable 에 함수 없음. 인코더 surface
  input zero-copy 전무. 인코더는 `dequeue_input_buffer → get_input_buffer →
  queue_input_buffer` 의 **ByteBuffer 모드만 지원**
- **`AImageReader`** — androidmedia 트리에 0회 등장. 디코더 출력 zero-copy
  미구현
- **`AHardwareBuffer`** — import/export 경로 0개. dma-buf 통합 없음
- **Camera2 NDK 통합** — 본디 androidmedia 영역 밖이라 당연히 없음

브랜치 이름 `aimagereader` 가 의미했던 부분 (디코더 출력 zero-copy + GL 렌더)
은 **이 머지 단계에 포함되지 않았다**. UBports 포럼에서 거론된 "데모 코드"는
후속 작업으로 남아 있거나 별도 트리에 있는 것으로 보임.

### 6.4 우리 작업의 가치 명제 재정립

**잃은 명제** (이미 upstream 에 있음):

- AMediaCodec NDK 호출 자체 — `gstamc-codec-ndk.c` 가 처리
- Java↔native 오버헤드 제거 — 해결됨
- encoder lifecycle / CSD / dynamic bitrate — `gstamcvideoenc.c` 가 처리
- `dlopen` 기반 NDK API level 호환성 — 처리됨

**여전히 유효한 명제** (upstream 미구현, 우리 빈자리):

1. **인코더 `createInputSurface` 모드** — surface input zero-copy.
   vtable 확장 + NDK/JNI 백엔드 양쪽 구현 필요
2. **AHardwareBuffer 입력** — Camera2 NDK 가 주는 AHardwareBuffer 를 인코더
   입력으로 직결. 현재 upstream 은 ByteBuffer memcpy 만 가능
3. **Camera2 NDK 와의 surface 공유 통합** — `ahc2src` 가 인코더의 input
   surface 를 capture session output target 으로 등록 (surface-bypass 확장)
4. **AImageReader 디코더 출력 zero-copy** (부가 가치) — 트랜스코드
   시나리오에서 디코더→인코더 zero-copy 완결

→ MR #4115 가 한 일 = **ByteBuffer 모드의 NDK 백엔드 머지**.

**학습 우선 관점에서 이게 의미하는 것**:

- upstream 이 *코덱 호출 코드의 정답지를 공개해 둔 상황* — 책으로 못 배우는
  실무 패턴 (vtable abstraction, dlopen 동적 로딩, dynamic bitrate, codec
  listing) 이 production-quality 로 다 들어있음
- 그 코드를 **읽고 + 옆에 wrapper(`ahc2enc`) 한 번 짜는 것**만으로도 코덱
  직무 학습 목표 대부분 달성 가능
- surface input zero-copy / AHardwareBuffer 통합은 **추가 도전 영역**으로
  남겨두고, 학습 의지가 더 있을 때만 진행 (§10.0 의 Option B)


7. 학습 스택 (아래 → 위)
-------------------------

### Layer 0: 디지털 비디오 기초

- YUV vs RGB, BT.601/709/2020, full/limited range
- chroma subsampling (4:4:4 / 4:2:2 / 4:2:0)
- stride, pitch, plane layout (NV12 / I420 / YV12)
- progressive vs interlaced

여기서 헷갈리면 위 전부 무너진다. 카메라 NV12 캡쳐가 인코더 입력과 안 맞아
색이 깨지는 버그 99%가 여기서 온다.

### Layer 1: 압축 이론 (JPEG → H.264)

- DCT, quantization, zigzag scan, run-length, Huffman → JPEG
- H.264는 추가로: motion estimation, CABAC/CAVLC, deblocking filter
- I/P/B frame, GOP, slice, macroblock(16x16) / CTU
- profile/level (Baseline/Main/High), bitrate control (CBR/VBR/CRF)

### Layer 2: H.264 비트스트림

- **NAL unit**, NALU 헤더, start code (`00 00 00 01`)
- **SPS / PPS / IDR / SEI** — MediaCodec의 `csd-0`/`csd-1`이 곧 SPS/PPS
- **Annex B vs AVCC** 두 포맷
- `h264parse`가 둘을 변환

### Layer 3: 컨테이너 (MP4)

- ISO BMFF (ISO/IEC 14496-12) — box/atom 구조
- 핵심 박스: `ftyp / moov / mvhd / trak / mdia / stbl / stsd / stts / stsc / stco / mdat`
- moov-at-end vs moov-at-front (faststart), fragmented MP4 (DASH/HLS)
- 도구: `MP4Box -info file.mp4`, `mp4dump`, gpac isobmff viewer
- "녹화 중 앱 죽으면 mp4가 깨지는 이유" → moov가 마지막에 쓰이는데 못 써서

### Layer 4: Android MediaCodec / Codec2 모델

- **버퍼 큐 모델**: input/output buffer index queue, dequeue → fill → queue → release
- **두 가지 입력 모드**:
  - ByteBuffer 모드: YUV 바이트 복사
  - **Surface 입력 모드**: `createInputSurface()` → 카메라/EGL이 직접 거기에 쓰면 zero-copy로 인코더에 입력 — 이 프로젝트 zero-copy 철학과 직결
- sync vs async (콜백) 모드
- **CSD**: 출력 첫 번째에 SPS/PPS가 별도 버퍼로 나옴
- **컬러 포맷 협상**: `COLOR_FormatYUV420Flexible`, `COLOR_FormatSurface`

### Layer 5: GStreamer 인코더 element

- `GstVideoEncoder` 베이스 클래스 상속
- `set_format`, `handle_frame`, `finish` 시그니처
- caps 협상 (`video/x-raw` ↔ `video/x-h264`, `stream-format=byte-stream/avc`, `alignment=au/nal`)
- 기존 `amcvideoenc` 코드가 최고 교재 — NDK로 다시 짜는 게 목표
- **MR #4115 (`aimagereader` 브랜치)** 의 NDK 호출 패턴이 더 직접적 레퍼런스


8. 학습 자료
-------------

### 픽셀 포맷 (NV12, YUV 등) — 책 한 권으로 충분

- **Keith Jack, "Video Demystified" (5th ed)** — 산업 표준 사전식.
  픽셀 포맷, 색공간, 인터페이스 다 들어있음. 통독 X, 사전처럼 펴는 책

### 코덱 본체 — 책 한 권으로 충분

- **Iain E. Richardson, "The H.264 Advanced Video Compression Standard"
  (2nd ed, 2010)** — 약 350페이지, 그림 많고 수식 적정선. H.264 마스터하면
  HEVC/AV1의 70%가 따라옴. **메인 통독 교재.**
- 가벼운 입문이 더 편하면 1판 "H.264 and MPEG-4 Video Compression" (2003)
  으로 시작

### 직관 / 무료 영상

- **Reducible** YouTube — "The Unreasonable Effectiveness of JPEG"
  (1시간 명작). DCT/quantization 직관
- **Computerphile** — JPEG DCT, H.264 짧은 영상 모음
- **vcodex.com** — Richardson 본인 운영, 무료 아티클
- 사용자가 찾은 **YouTube 멀티미디어 컴퓨팅 강의** (`PLxTRcvZ05F2_rSSgJoHrr9JXDO4_0raJ4`)
  — Layer 0~2 영상 자료로 활용

### NPTEL (대학 수준 무료 강좌)

- **P.K. Biswas (IIT Kharagpur), "Digital Image Processing"** — DCT/JPEG
  이론 최고급. 비디오/H.264는 안 다루므로 Richardson 책으로 보충
- nptel.ac.in에서 "Multimedia Processing", "Video Compression" 키워드로 추가 탐색

### Android-specific (책은 없음, 코드/문서로 흡수)

- **fadden bigflake mediacodec** — Google fadden 정리. MediaCodec 가이드의 정전
- **Grafika** (`google/grafika`) — fadden의 MediaCodec + Surface 예제. Java지만 모델 학습용
- **`media/NdkMediaCodec.h`** 헤더 정독
- **gst-plugins-bad `sys/androidmedia/gstamcvideoenc.c`** — JNI 버전 인코더 element
- **GStreamer MR #4115 `aimagereader` 브랜치** — NDK 호출 패턴 직접 레퍼런스 (디코더지만 API 동일)
- **FFmpeg `libavcodec/mediacodec*.c`** — NDK 직접 호출 클린 레퍼런스
- **Chromium `media/gpu/android/`** — 프로덕션 NDK 사용

### 픽셀 포맷 즉시 참조

- **fourcc.org**, **Microsoft Learn "Recommended 8-Bit YUV Formats"** — NV12 등 byte layout 그림


9. 실전 학습 순서 (4~8주)
--------------------------

1. **주 1** — 픽셀 포맷 직관(fourcc.org + Keith Jack 해당 챕터) + Reducible JPEG 영상 + Computerphile.
2. **주 2~3** — Richardson H.264 책 앞 5장 + ffmpeg로 raw YUV 인코딩 실습. NAL/SPS/PPS, MP4 박스 구조 학습.
3. **주 4** — fadden bigflake 정독 + Grafika `EncodeAndMuxTest` Java로 동작.
4. **주 5** — `NdkMediaCodec.h` 헤더 정독 + MR #4115 `aimagereader` 브랜치 코드 분석 (NDK 호출 패턴).
5. **주 6~7** — `ahc2enc/` 디렉토리 만들고 ByteBuffer 모드부터 동작 (본 문서 §10 마일스톤 M1~M3).
6. **주 8** — Surface input + GstContext 공유로 zero-copy 통합 (§10 M4~M5).

도달 후 이력서 한 줄:

> Camera2 NDK zero-copy capture → MediaCodec(Codec2) HW encoder → MP4
> 무복사 파이프라인 자작 (GStreamer element 2종: `ahc2src` / `ahc2enc`).
> 업스트림 androidmedia NDK 포팅 (MR #4115) 패턴 분석 후 인코더 + 카메라
> 통합으로 확장.


10. `ahc2enc` 설계 스케치
--------------------------

지금까지 분석한 내용 (Codec2 모델, MR #4115 머지 사실, upstream vtable 구조,
`ahc2src` 의 surface-bypass 경험) 을 토대로 한 `ahc2enc` 의 초기 설계.

### 10.0 구현 전략 — 3가지 옵션

§6 분석 결과 upstream 이 ByteBuffer NDK 백엔드를 이미 제공하므로, 우리
선택지가 다음 3개로 명확해진다.

**Option A — upstream 코드를 활용** (학습 우선, 권장)

§5.2 분석 결과 `libgstandroidmedia.a` 가 prebuilt 로 이미 링크되어 있어
**두 단계로 자연스럽게 학습 가능**:

- **A1: 블랙박스 방식 — pipeline 에서 element 직접 호출**
  - 코드 0줄. `amcvideoenc-...` element 명을 파이프라인에 박아 넣음
  - §4.6 의 데모 시나리오 (S1~S10) 가 다 여기 해당
  - 학습 영역: 코덱이 *사용자 관점에서* 어떻게 동작하는지 — bitrate, GOP,
    profile 같은 property 의미, EOS/CSD 처리 결과 관찰
  - 새 element 안 짜고도 **카메라 직무 면접 질문의 70% 답 가능**
  - 이 단계만으로도 학습 목표 상당 부분 달성

- **A2: 내부 API 직접 호출 — `gst_amc_codec_*` 콜**
  - GStreamer 트리에서 `gstamc-codec.h` 등 헤더만 우리 프로젝트로 복사
  - 새 `ahc2enc` element 작성. `gst_amc_codec_new(name, TRUE, &err)` 부터
    직접 호출 → vtable 이 NDK 백엔드를 호출 → AMediaCodec 까지 직결
  - 학습 영역: vtable abstraction, lifecycle, CSD 처리, ByteBuffer queue
    모델, dynamic bitrate API = **Codec2.0 직무 면접 질문 그대로**
  - 동작 범위: ByteBuffer 모드 한정 (surface input 은 vtable 에 없음)
  - 한계: internal API 라 GStreamer 버전 의존성 있음 (학습용으론 충분)

**Option B — vtable 자체를 확장** (선택 — 추가 도전 영역)
- `GstAmcCodecVTable` 에 다음 메서드 추가:
  - `create_input_surface(codec, &out_native_window, err)` → `ANativeWindow*`
  - `signal_end_of_input_stream(codec, err)`
  - (선택) `set_input_surface_geometry(...)` 등
- NDK 백엔드(`ndk/gstamc-codec-ndk.c`) 에 `AMediaCodec_createInputSurface`,
  `AMediaCodec_signalEndOfInputStream` dlsym + 구현
- JNI 백엔드(`jni/gstamc-jni.c`) 에 대칭으로 `MediaCodec.createInputSurface()`,
  `signalEndOfInputStream()` JNI 호출 구현
- 우리 `ahc2enc` 는 확장된 vtable 위에서 자연스럽게 surface input 모드 지원
- **이 vtable 확장 패치 자체를 upstream MR 로 분리 제출 가능** → 이력서/포트폴리오
  로 강력
- 학습 가치 최대 (Codec2 surface input 모델 + vtable 디자인 + upstream PR
  프로세스 경험)

**Option C — 완전 별도 element** (이전 안, 비추천)
- upstream API 안 쓰고 직접 `AMediaCodec_*` 호출
- 코드 중복: codec listing, format conversion, `dlopen` wrapper, error
  매핑 등이 모두 재구현
- upstream 머지 어려움
- **추천 안 함** — 좋은 vtable 이 이미 머지된 이상 바퀴를 재발명하지 않음

**권장 경로 (학습 우선): A1 → A2 → (선택) B**

1. **A1 (블랙박스, §4.6)** — 데모 시나리오 S1~S5 동작. 코덱이 무엇을 하는지
   사용자 관점에서 먼저 체험. 학습 시간 약 1~2주
2. **A2 (`ahc2enc` 작성)** — `gst_amc_codec_*` 직접 호출하는 wrapper element
   작성. 코덱 모델을 *코드 작성자 관점에서* 손에 익힘. 학습 시간 약 2~3주.
   **여기까지면 코덱 직무 학습 목표 달성**
3. **B (선택)** — vtable 확장으로 surface input zero-copy. 욕심날 때, 또는
   upstream 기여까지 가고 싶을 때만

### 10.1 위치와 역할

- **경로**: `app/src/main/jni/ahc2enc/`
- **베이스 클래스**: `GstVideoEncoder` — `set_format`, `handle_frame`, `finish`,
  `propose_allocation`, `decide_allocation`, `getcaps` 구현
- **역할**: `ahc2src` 의 출력을 받아 H.264 비트스트림을 생산. 다운스트림은
  `h264parse ! mp4mux ! filesink` 또는 `rtph264pay ! udpsink` 등.

### 10.2 caps 설계

```
sink caps (입력):
  video/x-raw(memory:GLMemory), format=RGBA, width=..., height=..., framerate=...
  video/x-raw, format=NV12, width=..., height=..., framerate=...
  video/x-raw(memory:AHardwareBuffer), format=NV12, ...    # zero-copy import
  video/x-raw(memory:AHardwareBuffer), feature=surface-input-bypass, ...
                                                            # surface input zero-copy

src caps (출력):
  video/x-h264, stream-format=byte-stream, alignment=au,
                profile=baseline|main|high, level=...
```

기본은 `byte-stream + alignment=au` (h264parse 가 어떤 형태든 변환).

### 10.3 입력 모드 — 3단계 점진적 구현

**Mode 1: ByteBuffer NV12 (가장 단순, 검증용)**

- `AMediaCodec_dequeueInputBuffer` → buffer index 획득
- `AMediaCodec_getInputBuffer` 로 매핑 → `gst_buffer_map(READ)` 한 NV12 데이터 `memcpy`
- `AMediaCodec_queueInputBuffer` 로 큐잉 (size, offset, pts, flags)
- 한 번 memcpy 발생하지만 디버깅/검증에 최적

**Mode 2: AHardwareBuffer 직결 (zero-copy 입력)**

- 입력 `GstBuffer` 의 `GstMemory` 가 AHardwareBuffer 백킹인지 확인
- `AHardwareBuffer_describe` 로 포맷/stride 확인 후 인코더 입력 포맷과 매칭
- 가능하면 ByteBuffer 인터페이스 우회 — 단, AMediaCodec NDK 가 직접
  AHardwareBuffer 임포트 API 를 명시적으로 제공하지 않으므로 실제로는
  대부분 Mode 3 가 더 자연스러움

**Mode 3: Surface input (진정한 zero-copy, 카메라 직결)**

- `AMediaCodec_createInputSurface` → `ANativeWindow *` 획득
- 이 surface 를 **`GstContext` 로 업스트림(`ahc2src`)에 전파** — 기존
  `ahc2sink` 의 surface-bypass 프로토콜을 인코더 입력용으로 확장
- `ahc2src` 가 이 surface 를 Camera2 capture session 의 output target 으로 등록
- 카메라 HAL 이 인코더 입력에 직접 픽셀 쓰기 → `GstBuffer` 에 픽셀 데이터
  통과 없음
- 인코더의 `handle_frame` 은 timestamp 만 받아 처리 (픽셀 데이터는 surface 경로로 이미 인코더에 들어와 있음)

구현 순서: **Mode 1 → 3** (Mode 2 는 옵션).

### 10.4 MediaCodec 설정 (`AMediaFormat`)

```c
AMediaFormat *fmt = AMediaFormat_new();
AMediaFormat_setString(fmt, "mime", "video/avc");
AMediaFormat_setInt32(fmt, "width", width);
AMediaFormat_setInt32(fmt, "height", height);
AMediaFormat_setInt32(fmt, "bitrate", bitrate);          /* prop */
AMediaFormat_setInt32(fmt, "frame-rate", fps);
AMediaFormat_setInt32(fmt, "i-frame-interval", gop_sec); /* prop */
AMediaFormat_setInt32(fmt, "color-format",
    /* Mode 1: */ COLOR_FormatYUV420SemiPlanar /* 또는 Flexible */
    /* Mode 3: */ COLOR_FormatSurface);
AMediaFormat_setInt32(fmt, "bitrate-mode", BITRATE_MODE_CBR);
/* optional: profile / level */

AMediaCodec *enc = AMediaCodec_createEncoderByType("video/avc");
AMediaCodec_configure(enc, fmt, NULL, NULL, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
/* Mode 3: */
ANativeWindow *input_surface = NULL;
AMediaCodec_createInputSurface(enc, &input_surface);
AMediaCodec_start(enc);
```

### 10.5 CSD (SPS/PPS) 처리

- 출력 첫 버퍼: `bufferInfo.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG` 세팅
- 내용: Annex-B 형식 (`00 00 00 01 <SPS NALU>` + `00 00 00 01 <PPS NALU>`)
- 처리 옵션:
  - (간단) 별도 `GstBuffer` 에 `GST_BUFFER_FLAG_HEADER` 붙여 다운스트림으로 push.
    `h264parse` 가 처리
  - (정석) src caps 의 `codec_data` 필드에 AVCC 변환해 세팅 후 비트스트림에는 SPS/PPS 미포함
- 최초 구현은 전자가 단순

### 10.6 출력 처리

비동기 모드 권장 (`AMediaCodec_setAsyncNotifyCallback`):

```c
/* on_output_available 콜백 */
ssize_t idx = AMediaCodec_dequeueOutputBuffer(codec, &info, 0);
uint8_t *buf = AMediaCodec_getOutputBuffer(codec, idx, &size);

if (info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG) {
    /* CSD — 위 §10.5 처리 */
} else {
    GstBuffer *out = gst_buffer_new_allocate(NULL, info.size, NULL);
    gst_buffer_fill(out, 0, buf + info.offset, info.size);
    GST_BUFFER_PTS(out) = info.presentationTimeUs * 1000;  /* ns 환산 */
    if (!(info.flags & AMEDIACODEC_BUFFER_FLAG_KEY_FRAME))
        GST_BUFFER_FLAG_SET(out, GST_BUFFER_FLAG_DELTA_UNIT);
    gst_video_encoder_finish_frame(encoder, frame /* with out */);
}
AMediaCodec_releaseOutputBuffer(codec, idx, false);
```

EOS: `info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM` → src pad 에 EOS event.

### 10.7 `ahc2src` 와의 surface 공유 — 프로토콜 확장

기존 `app/src/main/jni/common/gstahc2protocol.h` 는 `ahc2sink` 와의
surface-bypass 를 정의한다. 인코더용으로 확장:

```c
/* 가칭 — 실제 명명은 기존 컨벤션 따름 */
#define GST_AHC2_CONTEXT_TYPE_ENCODER_INPUT_SURFACE \
        "application/x-gst-ahc2-encoder-input-surface"

struct {
    ANativeWindow *surface;     /* 인코더 input surface */
    int width, height;
    int color_format;           /* COLOR_FormatSurface */
    /* ... timestamp 동기화용 ... */
};
```

`ahc2enc` 는 PLAYING 진입 직전 이 GstContext 를 upstream 으로 post.
`ahc2src` 는 이 context 를 catch 하면:

- 자신의 capture session 에 이 surface 를 output target 으로 추가
- `GstBuffer` 의 픽셀 페이로드를 skip 하고 metadata-only buffer 만 흘림
  (timestamp 동기화 + framing 신호)

미리보기 분기 (`tee` 후 GL preview) 가 함께 돌 때:

```
                  ┌─ queue ! glimagesink   (preview, AHardwareBuffer GL 경로)
ahc2src ─ tee ─┤
                  └─ queue ! ahc2enc ! h264parse ! mp4mux ! filesink
                            (surface input — pixel은 surface로, GstBuffer는 빈 메타)
```

→ 카메라 HAL 이 한 번의 캡쳐를 **두 surface(preview + encoder)** 에 동시에
쓰기. Camera2 NDK 의 multi-target session 기능 활용. 두 분기 모두 zero-copy.

### 10.8 비동기 vs 동기 모드

- **비동기 (콜백) 모드**: `AMediaCodec_setAsyncNotifyCallback` 으로 4개 콜백
  (`onAsyncInputAvailable`, `onAsyncOutputAvailable`, `onAsyncFormatChanged`,
  `onAsyncError`) 등록. GStreamer streaming thread 와 자연스러운 매핑.
- **동기 모드**: 별도 worker thread 에서 `dequeueOutput` 폴링.
- **권장**: 비동기 모드부터 시작. MR #4115 가 어느 모드를 쓰는지 확인 후
  맞추는 것도 좋음.

### 10.9 프로퍼티 설계

| 프로퍼티 | 타입 | 기본 | 설명 |
|---|---|---|---|
| `bitrate` | uint | 5000000 | bps |
| `bitrate-mode` | enum | cbr | cbr / vbr / cq |
| `gop-size` | uint | 2 | I-frame interval (초) |
| `profile` | enum | high | baseline / main / high |
| `level` | enum | auto | 4.0 / 4.1 / 4.2 / ... / auto |
| `input-mode` | enum | auto | auto / bytebuffer / surface |
| `codec-name` | string | NULL | 특정 코덱 강제 (예: `c2.qti.avc.encoder`) |

`bitrate` 는 실행 중 변경 가능하게 (`AMediaCodec_setParameter` 의
`video-bitrate`).

### 10.10 구현 마일스톤

M0~M4 는 **Option A (upstream API wrapper)**, M5~M8 은 **Option B (vtable 확장)**
영역.

| M | 옵션 | 목표 | 검증 |
|---|---|---|---|
| M0 | A | 디렉토리/Android.mk/plugin.c 스켈레톤. `gst-inspect-1.0 ahc2enc` 가 element 노출 | 빌드 통과, gst-inspect OK |
| M1 | A | `gst_amc_codec_new(is_encoder=TRUE)` + `configure` + `start`/`stop` lifecycle (upstream API 사용) | log 로 lifecycle 정상 |
| M2 | A | ByteBuffer NV12 모드 — videotestsrc 입력으로 H.264 byte-stream 출력 | `! filesink` 로 raw `.h264` 저장 후 ffplay 재생 |
| M3 | A | CSD 처리 (header buffer push) — `h264parse ! mp4mux ! filesink` 로 재생 가능 mp4 | VLC, ffprobe 로 확인 |
| M4 | A | `ahc2src ! ahc2enc` 카메라→인코더 동작 (1 memcpy 발생) | 실제 카메라 mp4. **Option A 완료 지점** |
| M5 | B | **vtable 확장**: `create_input_surface` / `signal_end_of_input_stream` 메서드 추가. NDK/JNI 백엔드 양쪽 구현 | upstream MR 으로 분리 가능한 단위로 정리 |
| M6 | B | `ahc2enc` 가 input surface 모드 사용 + GstContext 프로토콜 확장으로 `ahc2src` 와 surface 공유 | zero-copy 동작, perfetto / systrace 로 메모리 트래픽 감소 확인 |
| M7 | B | EOS drain (surface input 모드), flush, error 핸들링 | abnormal teardown 시 leak 없음 |
| M8 | B | tee 토폴로지 — 미리보기+녹화 동시 두 분기 모두 zero-copy | §4.4 / §10.7 그림 동작 |
| M9 (옵션) | — | HEVC (`video/hevc`), bitrate 동적 변경 (`gst_amc_codec_set_dynamic_bitrate` 활용) | 동일 검증 |

### 10.11 결정 필요 사항 (구현 시작 전 정해야 함)

1. **구현 옵션** — A (wrapper, ByteBuffer) 먼저 후 B (vtable 확장, surface input)
   진행 vs A 건너뛰고 바로 B. **권장: A → B** (§10.0)
2. **upstream 트리 위치** — `ahc2enc` 를 우리 프로젝트 (`app/src/main/jni/ahc2enc/`)
   에만 둘지, 아니면 upstream `gst-plugins-bad/sys/androidmedia/` 에 같이 둘지
3. **CSD 전달 방식** — header buffer push vs caps `codec_data` (전자 권장: 단순,
   `h264parse` 가 처리)
4. **Surface 공유 프로토콜** — 기존 `gstahc2protocol.h` 확장 vs 별도 파일
5. **최소 NDK API level** — `AMediaCodec_createInputSurface` 는 API 26+.
   upstream 은 이미 API 25+ 만 지원 (`amc: Remove support for API level < 25`
   커밋 참고) — 우리는 26 으로 잡으면 됨
6. **테스트 디바이스** — Qualcomm (c2.qti.avc.encoder) vs Google
   software (c2.android.avc.encoder) 어느 쪽을 1차 타겟으로
7. **dlopen vs 직접 링크** — upstream `gstamc-codec-ndk.c` 가 `dlopen("libmediandk.so")`
   를 사용. vtable 확장 시 같은 패턴 유지

### 10.12 위험 요소

- **컬러 포맷 미스매치** — 카메라가 주는 NV12 vs 인코더가 받는
  `COLOR_FormatYUV420SemiPlanar` 의 plane 순서/stride 가 미묘하게 다를 수
  있음. Mode 1 에서 색 깨짐 발생 시 stride alignment 부터 의심
- **Surface input timestamp** — Mode 3 에서 PTS 는 surface 입력 시점에
  카메라가 기록한 값이 자동 전달되는데, GStreamer segment 와의 동기화 주의
- **Vendor codec 마다 quirk** — `bitrate-mode`, `profile` 지원 범위가 다름.
  capability query (`AMediaCodec_getName`, `AMediaCodecList_*`) 필요할 수 있음
- **EOS drain** — `queueInputBuffer(.., BUFFER_FLAG_END_OF_STREAM)` 후 출력
  EOS 플래그가 올 때까지 drain 루프 필수

### 10.13 upstream androidmedia 와의 호환성 고려사항

§6 갱신에 따라 — upstream NDK 백엔드는 **이미 머지됨**, 인코더 element
(`gstamcvideoenc.c`) 도 vtable 위에서 동작 중. 우리 `ahc2enc` 는 이 생태계에
**기생하는 wrapper (Option A)** 로 시작해, 결국 **vtable 확장 PR (Option B)**
까지 같이 갈 수 있어야 한다. 그래서 7가지를 맞춰야 한다.

#### (1) 출력 비트스트림 표준 준수

- `stream-format=byte-stream` (Annex-B) 와 `stream-format=avc` (AVCC) 둘 다
  `h264parse` 가 변환 가능. 우리는 byte-stream 기본 + caps 협상으로 둘 다 지원
- vendor-specific SEI 메시지나 비표준 NAL 타입 절대 삽입 X
- profile/level 은 표준 정의 범위만
- **검증 파이프라인 (필수 회귀 테스트)**:
  ```
  ahc2src ! ahc2enc ! h264parse \
          ! amcviddec-<MR4115-ndk> \
          ! videoconvert ! autovideosink
  ```
  이 루프백이 동작해야 양쪽이 호환된다고 말할 수 있음

#### (2) 공통 헬퍼 코드 재사용 (중복 금지)

upstream 에 이미 머지된 공통 모듈을 **그대로 호출** 하고, 같은 일을 우리 트리에서
다시 구현하지 않음:

- `gst_amc_codec_*` (gstamc-codec.h) — lifecycle, dequeue/queue, format
- `gst_amc_format_*` (gstamc-format.h) — `AMediaFormat` ↔ `GstStructure` 변환
- `gstamc-constants.h` — `COLOR_Format*` 등 enum
- `gstamc-codeclist.h` — `MediaCodecList` 조회
- `gstamc-utils.h` — 공용 helper

**원칙**:
- Option A 단계에서는 위 API 를 **그대로 호출만 함**
- Option B 단계에서 vtable 자체에 메서드 추가 (`create_input_surface` 등) —
  공통 헬퍼는 건드리지 않고 새 인터페이스만 확장

#### (3) upstream 머지 호환성

둘 다 결국 `gst-plugins-bad/sys/androidmedia/` 로 머지가 목표라고 가정:

- **파일 명명 컨벤션 일치** — 기존 `gstamc*` prefix 유지하거나, NDK 버전
  명확히 분리 (`gstamcndk*` 등). 우리만 `gstahc2enc.c` 식으로 외따로 가지 않음
- **NDK API level 요구사항 일치** — MR #4115 가 `__ANDROID_API__ >= N` 으로
  분기한다면 우리도 동일 N
- **빌드 시스템 일치** — cerbero recipe 가 둘 다 같은 옵션으로 빌드되도록.
  Meson option (`-Dandroidmedia=enabled`) 같은 flag 공유
- **GLib/GObject 컨벤션** — element 등록, property 명명, debug category
  prefix 모두 MR #4115 와 같은 스타일

#### (4) CSD (SPS/PPS) 포맷 마샬링 일치

- 인코더 출력 CSD: `BUFFER_FLAG_CODEC_CONFIG` 버퍼에 Annex-B 형식 SPS+PPS
- 디코더 입력 CSD: `csd-0` (SPS), `csd-1` (PPS) 를 MediaFormat 에 세팅 (Annex-B
  내용 그대로)
- **MR #4115 의 디코더가 csd-0/csd-1 을 어떻게 파싱하는지 먼저 확인 후**
  우리 인코더가 같은 포맷으로 emit. 사실상 표준이라 충돌 가능성 낮지만,
  byte order / start code 포함 여부에서 미묘한 차이 가능 — 반드시 검증

#### (5) decoder → encoder 트랜스코드 zero-copy (미래 확장)

현재 upstream 디코더 (`gstamcvideodec.c`) 는 ByteBuffer / SurfaceTexture 출력
까지만 지원. **AImageReader 기반 zero-copy 디코더 출력은 미구현** — 본 시나리오는
미래 확장 영역.

만약 후속 작업으로 디코더 측에 `AImageReader` 가 추가된다면 (UBports의 `aimagereader`
브랜치가 머지되거나 별도 PR 로 들어오면), 그 출력은 `AImage` → `AHardwareBuffer`
백킹이 되어 우리 `ahc2enc` 가 surface input 으로 직결 받을 수 있음:

```
filesrc ! qtdemux ! h264parse \
        ! amcviddec-<MR4115-ndk>           # AImageReader → AHardwareBuffer
        ! capsfilter caps="video/x-raw(memory:AHardwareBuffer)" \
        ! ahc2enc                          # AHardwareBuffer → surface input
        ! h264parse ! mp4mux ! filesink
```

성립 조건 (현재 모두 미충족):
- upstream 디코더에 `AImageReader` 출력 경로 추가됨
- 디코더가 `GstMemory` 에 `AHardwareBuffer` 노출 (`GstAhc2HwbAllocator`
  또는 동등한 allocator)
- 우리 인코더 입력 caps 에 `memory:AHardwareBuffer` feature
- 두 element 가 같은 BufferPool 컨벤션 공유 — 우리 `GstAhc2HwbPool` 과 동등

→ 현시점에서는 **카메라 → 인코더 zero-copy** (Camera2 NDK + Mode 3 surface
input) 가 우선이고, 트랜스코드 zero-copy 는 upstream 디코더가 따라온 뒤
자동으로 가능해지는 보너스 영역

#### (6) GstContext / GstMeta 네임스페이스 분리

- 우리가 정의할 GstContext type:
  `application/x-gst-ahc2-encoder-input-surface` (가칭)
- MR #4115 가 사용 가능한 type 들과의 충돌 방지: prefix 를 `gst-ahc2-` 로
  통일하거나, 명확히 `gst-androidmedia-` 같은 공통 prefix 협의
- `GstMeta` (예: AHardwareBuffer 핸들 부착용 메타) 도 동일 원칙

#### (7) 테스트 매트릭스

호환성 검증용 파이프라인 모음:

| # | 파이프라인 | 검증 대상 |
|---|---|---|
| T1 | `ahc2src ! ahc2enc ! filesink` (raw `.h264`) | 인코더 단독 |
| T2 | `videotestsrc ! ahc2enc ! h264parse ! mp4mux ! filesink` | 카메라 무관 인코더 |
| T3 | `filesrc ! qtdemux ! amcviddec-<NDK> ! autovideosink` | MR #4115 디코더 단독 |
| T4 | `ahc2src ! ahc2enc ! h264parse ! amcviddec-<NDK> ! autovideosink` | **루프백 (양쪽 호환)** |
| T5 | `filesrc ! qtdemux ! amcviddec-<NDK> ! ahc2enc ! mp4mux ! filesink` | **트랜스코드 (zero-copy 목표)** |
| T6 | `ahc2src ! tee ! { ahc2enc ! mux ! filesink, glimagesink }` | 미리보기+녹화 동시 |

T4 와 T5 가 핵심. T5 의 zero-copy 가 성공하면 **단순 인코더 element 가
아니라 androidmedia NDK 전 경로의 zero-copy 통합 솔루션**으로 포지셔닝 가능.


11. 다음 단계 진입 체크리스트
------------------------------

`ahc2enc` 시작 전 (학습):

- [ ] Layer 0~3 (YUV / H.264 NAL / MP4) 개념 정리 완료
- [ ] Grafika 의 MediaCodec + Surface 예제 Java 로 동작 확인
- [ ] upstream **머지된 NDK 백엔드** 정독:
  - [ ] `gstamc-codec.h` — vtable 인터페이스
  - [ ] `ndk/gstamc-codec-ndk.c` (584줄) — NDK 구현
  - [ ] `gstamcvideoenc.c` 의 vtable 호출 흐름
- [ ] `NdkMediaCodec.h` 헤더 정독

**Option A1 — 블랙박스 데모 시나리오 (코드 거의 없음, §4.6)**:

- S1 진행 상황 (§12 상세 계획):
  - [x] **Phase 0 완료 (2026-05-14)** — PC 에서 `videotestsrc ! x264enc ! mp4mux ! filesink` 동작, `-e` 플래그 유무에 따른 mp4 정상/깨짐 직접 검증. 세 파일을 폰으로 push 해 실 디바이스 재생 확인
  - [x] **Phase 1 완료 (2026-05-14)** — Android `ahc2src ! videoconvert ! capsfilter(I420,720p,30fps) ! x264enc ! h264parse ! mp4mux ! filesink` 파이프라인 standalone 동작. play 버튼 long-click 으로 trigger, 30초 녹화, EOS → NULL, mp4 정상 (`Duration 29.6s, Seekable yes, H.264 Constrained Baseline, 1280×720`). 학습 발견: 실측 19.3fps — x264enc SW 가 30fps 못 따라감, `amcvideoenc-*` HW swap 필요성 데이터로 확인. 빌드 시 발견: `x264` plugin 은 `GSTREAMER_PLUGINS_CODECS_RESTRICTED` 그룹이라 Android.mk 에 추가 필요했음
  - [x] **Phase 2 완료 (2026-05-14)** — 녹화 toggle UI (`btn_record` overlay) + 상태 머신 (`recording` flag) + 타이머 + `nativeStartRecord(path)` / `nativeStopRecord()` 분리. stop 은 EOS 만 보내고 즉시 return, cleanup 은 thread 가 처리 (ANR 방지). 2개 녹화 검증 (12.67s, 11.04s, Seekable yes, 1280×720@30fps). 타임스탬프 파일명 `clip_yyyymmdd_HHMMSS.mp4`. **의도하지 않은 학습 발견 — GStreamer context propagation 의 사이클 의존성**: NULL→PLAYING 사이클 후 `ahc2src` 의 `self->gl_display` 가 손실되어 caps 협상에서 `texture-target=external-oes` 가 advertise 안 됨 → preview 복귀가 zero-copy 깨진 `texture-target=2D` 경로로 falback. 해결: `record_thread_func` 의 cleanup 직전에 `GstContext` (GL display + app_context) 를 preview pipeline 에 **수동 재 push** → ahc2src 의 `set_context` vfunc 재호출 → `self->gl_display` 다시 채워짐 → external-oes 복원. 이건 ROADMAP 에 없던 발견, 책으로 못 배우는 실무 버그류
  - [x] **x264enc → `amcvidenc-*` HW swap 완료 (2026-05-14, §12.11)** — `pick_hw_h264_encoder()` 가 vendor codec (`amcvidenc-omxqcomvideoencoderavc`) 우선 검출, SW fallback (x264enc). Snapdragon 865 의 OMX.qcom VPU 사용 확인. **HW 가속 효과 직접 검증**: SW (Phase 1) 19.3fps frame drop → HW **29.97fps NTSC 안정**, profile=Baseline, bitrate=2.74Mbps. **학습 발견 1 — element 이름 컨벤션 변경**: ROADMAP §12.11 예시는 `amcvideoenc-*` 였는데 GStreamer 1.26 실제 등록 이름은 **`amcvidenc-*`** (`o` 없음). 디버깅 path: factory list dump 로 진짜 이름 확인 → prefix 매치 수정. **학습 발견 2 — use-after-free 미니 버그**: `g_free(hw_enc_name)` 가 `enc_name` 변수를 가리키는 시점에 호출되어 후속 `GST_INFO` 가 깨진 문자 출력 (`encoder=����z`). `enc_name_owned` 로 ownership 명시 + 모든 사용 후 free 로 수정
  - [ ] Phase 3 — 에러/엣지 케이스
- [x] **S2 완료 (2026-05-14) — tee 동적 add/remove 로 미리보기+녹화 동시 동작.** 실 디바이스 검증: REC/STOP 사이클 동안 ahc2src 가 frame push 끊김 없이 540 frame (40초 분량) 흘림. mp4 정상 (Duration 9.5s, Seekable yes, 30.25fps NTSC). **이 작업이 책 한 권 분량의 실무 디버깅**. 진단/실패한 5가지 가설 + 최종 해결책 5가지 누적:
  - **수정 1 — `ahc2src.set_caps` idempotent 만듦**: 핵심 버그였음. 같은 caps 로 재호출되면 `cleanup_capture` + AImageReader/CaptureSession 재생성하던 것을, *세션 유지* 로 변경. 이건 모든 GStreamer source element 의 표준 책임이며 ahc2src 가 "다른 GStreamer 요소와 진짜 호환되는" 핵심
  - **수정 2 — preview + record capsfilter 일관성**: NV12 + 1280×720 + 30fps 양쪽 강제. tee 의 caps intersect 시 ahc2src 의 caps 변경 자체가 안 일어나게 함. (이 GStreamer Android 1.26 빌드의 `glcolorconvert` 가 `texture-target=external-oes` 변환 미지원이라 NV12 sysmem 일관성 선택 — preview GL zero-copy trade-off)
  - **수정 3 — `tee.allow-not-linked=TRUE` + queue leaky=downstream**: 두 분기 backpressure 격리
  - **수정 4 — START 시 tee 새 srcpad 에 `BLOCK_DOWNSTREAM` probe**: caps 협상 동안 ahc2src 까지 flush/reconfigure 전파 차단
  - **수정 5 — STOP 시 `gst_pad_unlink(tee_pad, ghost)` 먼저** 후 `queue.sink` 에 EOS inject: tee 의 src_record 가 EOS state 가 되어 ahc2src 의 다음 push 가 GST_FLOW_EOS 받고 basesrc 영구 pause 되는 문제 회피
- [ ] **실패한 가설 5가지 (학습 정리)** — `gst_element_sync_state_with_parent` 단순 패턴, `set_locked_state(TRUE)` 격리, glupload+glcolorconvert+gldownload GL chain, glupload 제거 + glcolorconvert-only, NV12 강제만. 각각 다른 layer 의 한계 (state propagation, flushing pad, GL stack 한계, sink template 호환성, caps 변경 trigger) 가 드러남. **이 5가지 실패의 원인 분석 자체가 GStreamer 시스템 통합의 본질 — 보스반도체 직무 면접 토픽으로 자료화 가치 큼**
- [x] **D 시도 — GL zero-copy 회복 (2026-05-14, 진단 완료/회귀)**:
  - `ahc2src` 의 EGLImage 바인딩을 `GL_TEXTURE_EXTERNAL_OES` → `GL_TEXTURE_2D` 로 변경 + caps advertise 도 `texture-target=2D` 로 + capsfilter 에 GLMemory 강제
  - **결과**: 화면이 raw YUV bytes 로 잘못 sample 되어 이상한 색 표시. REC/STOP 자체는 정상 동작 (같은 잘못된 색의 mp4)
  - **확정 결론**: AHardwareBuffer 의 EGLImage 의 **자동 YUV→RGB 변환은 `GL_TEXTURE_EXTERNAL_OES` 바인딩에서만 동작**. 2D 바인딩 시엔 raw bytes 노출. GL zero-copy 회복하려면 **ahc2src 안에 자체 YUV→RGB shader 작성** (samplerExternalOES → sampler2D RGBA 변환) 또는 **`glcolorconvert` 의 external-oes shader 패치** — 별도 큰 작업
  - 회귀: NV12 sysmem 일관성 (S2 안정 상태) 으로 복귀. preview glimagesink 내부 자동 glupload 로 약간의 CPU 비용 트레이드오프. 합리적 선택
  - **학습 결론 — 보스반도체 직무 자료**: external-oes 의 진짜 가치는 *카메라 YUV → GL RGB 자동 변환* 이고, 이걸 잃으면 zero-copy 도 함께 잃음. GStreamer 빌드의 GL stack 한계가 zero-copy 시스템 통합의 결정적 제약. 벤더가 자체 빌드/component 만드는 이유
- [ ] S3: JPEG 스냅샷 동작
- [ ] (선택) S4: splitmuxsink 자동 분할
- [ ] (선택) S5: UDP/RTP → PC 수신 동작
- [ ] 각 시나리오에서 mp4 가 깨질 때 / 정상일 때 차이 (EOS 처리) 직접 관찰

**Option A2 — `ahc2enc` wrapper (M0~M4)**:

- [ ] `ahc2enc/` 디렉토리 + Android.mk + plugin.c + gstahc2enc.h/c 스켈레톤 (M0)
- [ ] `gst_amc_codec_new(is_encoder=TRUE)` lifecycle 사용 (M1)
- [ ] ByteBuffer 모드 인코딩 → raw `.h264` (M2 / 테스트 T1, T2)
- [ ] CSD 처리 → 재생 가능 mp4 (M3)
- [ ] `ahc2src ! ahc2enc` 카메라 통합, ByteBuffer 모드 (M4)

**Option B — vtable 확장 + surface input zero-copy (M5~M8)**:

- [ ] `GstAmcCodecVTable` 에 `create_input_surface` / `signal_end_of_input_stream` 추가 (M5)
- [ ] NDK 백엔드에서 `AMediaCodec_createInputSurface` dlsym + 구현 (M5)
- [ ] JNI 백엔드에서 `MediaCodec.createInputSurface()` 대칭 구현 (M5)
- [ ] vtable 확장 패치를 upstream MR 으로 분리 정리 (M5 마무리)
- [ ] `ahc2enc` 가 input surface 모드 + GstContext 로 `ahc2src` 와 surface 공유 (M6)
- [ ] EOS drain, flush, error (M7)
- [ ] tee 미리보기 + 녹화 두 분기 모두 zero-copy (M8 / 테스트 T6)

호환성 검증:

- [ ] **루프백 T4**: `ahc2src ! ahc2enc ! h264parse ! amcviddec-* ! sink` 동작
- [ ] **트랜스코드 T5** (upstream 디코더가 AImageReader 도입 후 가능):
      `filesrc ! amcviddec-* ! ahc2enc ! filesink` 동작
- [ ] 공통 헬퍼 / 컨벤션 / NDK API level / cerbero 빌드 옵션이 upstream 과 일치
- [ ] GstContext / GstMeta 네임스페이스 충돌 없음


12. S1 구현 계획 — x264enc 기반 녹화 데모 (상세)
-------------------------------------------------

§4.6 의 S1 (녹화 버튼 → mp4 저장) 을 첫 데모로 만든다. **`x264enc` (소프트웨어
인코더) 부터** 시작하는 이유는 디바이스 의존 0, 가장 빠른 첫 동작, 코덱 학습
초점이 코드 흐름에 가기 때문. 동작 검증 후 `amcvideoenc-*` 으로 swap 한다.

### 12.0 목표와 성공 기준

**목표**: 카메라 미리보기 중 녹화 버튼 누르면 mp4 파일이 sdcard 에 저장되고,
다시 누르면 정지. **VLC 또는 ffprobe 로 재생 가능한 정상 mp4** 가 핵심
성공 기준 (단순 파일 생성 X — moov 까지 정상 작성되어야 함).

**성공 정의**:
- [ ] 녹화 시작/정지 toggle 동작
- [ ] 결과 mp4 가 VLC 에서 재생됨
- [ ] `ffprobe out.mp4` 가 정상 stream 정보 출력
- [ ] 녹화 중 앱 강제 종료 시에도 부분 데이터 살아남도록 (선택, splitmuxsink 단계)
- [ ] EOS 흐름 (`gst_element_send_event(pipeline, gst_event_new_eos())`) 후
      파이프라인이 정상 NULL 까지 도달

### 12.1 현재 앱 구조 진단

`app/src/main/jni/android_camera.c` 에서 파이프라인을 **코드로** 구성 (gst_parse_launch
아님):

```c
ahc->ahcsrc    = gst_element_factory_make ("ahc2src", "ahcsrc");
ahc->capsf     = gst_element_factory_make ("capsfilter", "capsf");
ahc->vsink     = gst_element_factory_make ("glimagesink", "vsink");
/* 현재: ahc2src ! capsfilter ! glimagesink */
```

이 구조의 장점: 녹화 element 들을 **동적으로 add/remove** 가능 (선언적 문자열
파이프라인 대비).

### 12.2 파이프라인 설계 — 3가지 옵션

**Option α — 별도 파이프라인 교체 (가장 단순)**

녹화 시작 → 기존 preview 파이프라인 STOP → 녹화 전용 파이프라인 START.
녹화 끝 → 다시 preview 파이프라인 START.

```
[idle]   ahc2src ! glimagesink
[record] ahc2src ! videoconvert ! x264enc ! h264parse ! mp4mux ! filesink
```

장점: 가장 간단. caps 협상 충돌 없음. lifecycle/EOS 학습에 최적.
단점: 녹화 중 preview 끊김. 데모 UX 안 좋음.
**→ S1 의 1차 목표로 권장.** S2 에서 tee 로 발전.

**Option β — tee + valve 동적 분기**

미리보기와 녹화를 한 파이프라인 안에 두고 `valve` 로 녹화 분기 on/off.

```
ahc2src ! tee name=t \
  t. ! queue ! glimagesink \
  t. ! queue ! valve name=rec drop=true ! videoconvert ! x264enc ! h264parse \
            ! mp4mux ! filesink location=...
```

장점: 미리보기 안 끊김. 실 카메라 앱 패턴.
단점: 시작 시점부터 인코더 파이프라인 빌드, 녹화 안 할 때도 valve 까진 동작.
EOS 처리 까다로움 (valve close → mp4mux 가 EOS 못 받음 문제).

**Option γ — tee + 동적 link/unlink**

녹화 시작 시 tee 의 새 src pad 를 동적으로 요청해서 인코더 체인을 link,
녹화 정지 시 EOS 후 unlink.

장점: 진짜 카메라 앱 패턴. EOS 처리 깔끔.
단점: `gst_element_request_pad` / `gst_pad_link` / probe 기반 정지 등 GStreamer
중급 패턴. S1 첫 시도엔 부담.

**권장**: **Option α 로 S1 완성** → S2 에서 Option β 또는 γ 로 진화.

### 12.3 S1 파이프라인 (Option α, x264enc)

```
ahc2src ! videoconvert ! video/x-raw,format=I420 \
        ! x264enc tune=zerolatency speed-preset=ultrafast bitrate=2000 \
        ! h264parse \
        ! mp4mux \
        ! filesink location=/storage/emulated/0/Movies/gst_ahc2/clip_<timestamp>.mp4
```

**element 선택 이유**:
- `videoconvert` — ahc2src 가 GLMemory(RGBA) 또는 NV12 출력. x264enc 는 I420
  선호 → 변환 필요. **이 element 가 zero-copy 깨는 지점** (학습 포인트)
- `x264enc tune=zerolatency` — B-frame 안 쓰는 모드. 실시간 캡쳐에 적합
- `speed-preset=ultrafast` — 인코딩 속도 최우선. 모바일 CPU 가 1080p30 못
  버티니 일단 빠르게
- `bitrate=2000` — 2 Mbps (kbps 단위). 1080p 면 부족, 720p 면 충분
- `h264parse` — x264enc 출력의 byte-stream 을 mp4mux 가 받을 수 있는 형태로
  (alignment=au, codec_data 채움)
- `mp4mux` — ISO BMFF muxer. **EOS 받아야 moov 작성** — 핵심
- `filesink` — 파일 저장

**해상도 권장**:
- 1차 시도: **720p (1280×720) @ 30fps** — 모바일 CPU 로 x264enc 가능
- 1080p 는 device 따라 frame drop. 검증 후 시도

### 12.4 단계별 구현 (Phase 0 → 3)

#### Phase 0 — PC 에서 x264enc 동작 확인 (30분)

먼저 Android 와 무관하게 x264enc 자체가 동작하는지 PC GStreamer 로 확인.
videotestsrc 입력으로 mp4 생성:

```bash
gst-launch-1.0 -e videotestsrc num-buffers=300 \
  ! video/x-raw,format=I420,width=1280,height=720,framerate=30/1 \
  ! x264enc tune=zerolatency speed-preset=ultrafast bitrate=2000 \
  ! h264parse ! mp4mux ! filesink location=/tmp/test.mp4

ffprobe /tmp/test.mp4   # 결과 확인
vlc /tmp/test.mp4
```

`-e` 플래그가 **중요** — Ctrl+C 시 EOS 보내고 normally 종료. 없으면 mp4 깨짐.
**이게 S1 의 핵심 학습 포인트** (EOS → moov).

#### Phase 1 — Android 에서 녹화 파이프라인 standalone 동작 (1~2일)

기존 preview 파이프라인 잠시 무시. 새 녹화 파이프라인을 코드에 추가:

```c
/* android_camera.c 에 신규 함수 */
static GstElement *
ahc_create_record_pipeline (const char *out_path)
{
  GstElement *p = gst_pipeline_new ("rec");
  GstElement *src    = gst_element_factory_make ("ahc2src",     "ahcsrc");
  GstElement *vconv  = gst_element_factory_make ("videoconvert","vconv");
  GstElement *capsf  = gst_element_factory_make ("capsfilter",  "capsf");
  GstElement *enc    = gst_element_factory_make ("x264enc",     "enc");
  GstElement *parse  = gst_element_factory_make ("h264parse",   "parse");
  GstElement *mux    = gst_element_factory_make ("mp4mux",      "mux");
  GstElement *sink   = gst_element_factory_make ("filesink",    "sink");

  GstCaps *caps = gst_caps_from_string (
      "video/x-raw,format=I420,width=1280,height=720,framerate=30/1");
  g_object_set (capsf, "caps", caps, NULL);
  gst_caps_unref (caps);

  g_object_set (enc,  "tune", 0x4 /* zerolatency */,
                      "speed-preset", 1 /* ultrafast */,
                      "bitrate", 2000, NULL);
  g_object_set (sink, "location", out_path, NULL);

  gst_bin_add_many (GST_BIN (p), src, vconv, capsf, enc, parse, mux, sink, NULL);
  if (!gst_element_link_many (src, vconv, capsf, enc, parse, mux, sink, NULL)) {
    GST_ERROR ("link failed");
    gst_object_unref (p);
    return NULL;
  }
  return p;
}
```

이 파이프라인을 PLAYING 시키고 30초 후 EOS → NULL → mp4 정상 종료 확인.

**검증**:
- `adb pull /storage/emulated/0/Movies/gst_ahc2/clip_*.mp4`
- 로컬에서 `ffprobe`, `vlc` 로 재생

#### Phase 2 — UI 통합 + toggle (3~5일)

**UI 변경**:
1. `res/layout/main.xml` 에 녹화 버튼 추가
2. `MainActivity` 또는 `CameraActivity.java` 에 toggle 핸들러
3. JNI 함수 노출: `nativeStartRecord(String path)`, `nativeStopRecord()`

**상태 머신**:
```
IDLE  ──[startRecord(path)]──►  RECORDING
RECORDING ──[stopRecord]──► STOPPING ──[EOS bus message]──► IDLE
```

**핵심 흐름** (JNI 측):
```c
/* nativeStartRecord */
1. preview pipeline → PAUSED → NULL
2. record pipeline 생성 (Phase 1 코드)
3. record pipeline → PLAYING
4. state = RECORDING

/* nativeStopRecord */
1. gst_element_send_event(record_pipeline, gst_event_new_eos());
   // 이게 핵심 — mp4mux 가 EOS 받아야 moov 작성
2. bus 에서 GST_MESSAGE_EOS 대기 (timeout 3초)
3. record pipeline → PAUSED → NULL → unref
4. preview pipeline → PAUSED → PLAYING
5. state = IDLE
```

**주의 — EOS 안 보내고 NULL 만 하면 mp4 깨짐.** 이 한 줄이 S1 의 학습
핵심이고 §4.6 의 "EOS → moov 작성" 의 실체.

#### Phase 3 — 에러/엣지 케이스 (2~3일)

- 녹화 중 앱 백그라운드: `onPause` 에서 stopRecord 자동 호출
- 디스크 풀: `mp4mux` 가 에러 message → 사용자 알림
- 같은 파일 이미 존재: 타임스탬프 기반 파일명 (`clip_yyyymmdd_hhmmss.mp4`)
- 카메라 disconnect 도중: `ahc2src` 에러 → 정지 + cleanup
- 첫 frame 안 들어와도 EOS: timeout 시 강제 NULL (이 경우 mp4 0 byte)

### 12.5 UI 변경 (Java 측)

```xml
<!-- res/layout/main.xml — 기존 SurfaceView 위에 overlay -->
<FrameLayout ...>
  <SurfaceView android:id="@+id/surface" .../>

  <Button android:id="@+id/btn_record"
          android:text="● REC"
          android:textColor="#FF0000"
          android:layout_gravity="bottom|center_horizontal"
          android:layout_marginBottom="32dp"/>

  <TextView android:id="@+id/txt_timer"
            android:layout_gravity="bottom|end"
            android:textColor="#FFFFFF"/>
</FrameLayout>
```

```java
// CameraActivity.java 추가
private boolean recording = false;

btn_record.setOnClickListener(v -> {
    if (!recording) {
        String path = getMoviesDir() + "/clip_" + timestamp() + ".mp4";
        if (nativeStartRecord(path)) {
            recording = true;
            btn_record.setText("■ STOP");
            startTimer();
        }
    } else {
        nativeStopRecord();   // 동기적으로 EOS 까지 대기
        recording = false;
        btn_record.setText("● REC");
        stopTimer();
    }
});

// JNI 함수
public static native boolean nativeStartRecord(String path);
public static native void nativeStopRecord();
```

### 12.6 파일 경로 / scoped storage (Android 11+)

Android 11 이상은 `/sdcard/Movies/` 직접 쓰기 제한. 두 방법:

**방법 1 (앱 전용, 가장 간단)**:
- `getExternalFilesDir(Environment.DIRECTORY_MOVIES)` 사용
- 경로: `/storage/emulated/0/Android/data/<package>/files/Movies/`
- 권한 없이 쓰기 가능. 앱 삭제 시 같이 삭제됨
- **데모용으로 충분, S1 권장**

**방법 2 (공유 Movies, 제대로)**:
- MediaStore API + `MediaStore.Video.Media.EXTERNAL_CONTENT_URI`
- `ContentResolver.insert` 로 `Uri` 받고, `openFileDescriptor` 로 fd 얻음
- GStreamer `filesink` 의 `fd=` property 또는 `fdsink` 사용
- S1 1차엔 부담. S2 또는 그 후 단계

### 12.7 권한

`AndroidManifest.xml` 에 카메라 권한은 이미 있을 것. 추가 필요:
- Android 10 이하: `WRITE_EXTERNAL_STORAGE` (방법 2 가는 경우만)
- Android 11+: scoped storage 면 권한 추가 불필요 (방법 1)
- Android 13+: 미디어 파일 읽기 권한은 `READ_MEDIA_VIDEO` 등 세분화 (읽을 일 있을 때만)

방법 1 채택 시 추가 권한 0 — **권장**.

### 12.8 핵심 학습 포인트 (S1 끝났을 때 답할 수 있어야 하는 것)

- "왜 mp4 가 EOS 안 받으면 깨지나?" → moov atom 이 mdat 뒤에 와서, EOS
  타이밍에 mp4mux 가 moov 작성. EOS 못 받으면 moov 없어 player 가 못 읽음
- "x264enc 와 amcvideoenc-* 차이?" → SW vs HW. 모바일에선 HW 가 거의 강제
- "videoconvert 가 zero-copy 깨는 이유?" → GLMemory 또는 NV12 → I420 변환
  과정에서 CPU 메모리 복사
- "h264parse 가 왜 필요?" → x264enc 의 byte-stream 형식을 mp4mux 가 받기
  좋게 (alignment, codec_data)
- "tune=zerolatency 가 뭘 하는가?" → B-frame 끄고 lookahead 줄임 → 지연 ↓
  대신 압축률 ↓

### 12.9 다음 단계 (S2 로의 진화 hooks)

S1 완성 후 S2 (preview + 녹화 동시) 로 갈 때:

1. Phase 1 의 별도 record pipeline 을 main pipeline 안에 `tee` 로 통합
2. tee 뒤 record 분기를 valve 또는 동적 pad 로 on/off
3. preview 분기의 GLMemory 와 record 분기의 sysmem NV12 caps 협상 충돌
   주의 (각 분기 앞에 `queue` 필수)
4. Option γ (동적 link) 가 가장 깔끔 — pad probe + EOS 푸시 + unlink

### 12.10 Phase 우선순위 + 시간 예상

| Phase | 작업 | 시간 | 학습 핵심 |
|---|---|---|---|
| **0** | PC 에서 `videotestsrc ! x264enc ! mp4mux ! filesink` 동작 + `ffprobe` 검증 + `-e` flag 의미 체감 | 0.5일 | EOS → moov 의 본질 |
| **1** | Android 에서 record-only 파이프라인 standalone 동작. 30초 녹화 후 mp4 생성 + `adb pull` 로 검증 | 1~2일 | gst_element_factory_make + link + EOS 흐름 |
| **2** | 녹화 버튼 UI + JNI nativeStartRecord/Stop + 상태 머신 (Option α 교체) | 3~5일 | pipeline lifecycle, 버스 메시지 처리 |
| **3** | 에러/엣지 (앱 백그라운드, 디스크 풀, 파일명) | 2~3일 | 견고성 |
| **합계** | | **약 1~2주** | |

### 12.11 S1 완료 후 → `amcvideoenc-*` swap (반나절)

Phase 2 동작하면 element 한 줄만 바꿔서 HW 인코더로 swap:

```c
/* x264enc → amcvideoenc-* */
GList *factories = gst_element_factory_list_get_elements(
    GST_ELEMENT_FACTORY_TYPE_ENCODER | GST_ELEMENT_FACTORY_TYPE_MEDIA_VIDEO,
    GST_RANK_NONE);
const char *enc_name = NULL;
for (GList *l = factories; l; l = l->next) {
    const char *name = gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(l->data));
    if (g_str_has_prefix(name, "amcvideoenc-") && strstr(name, "avc")) {
        enc_name = name;   /* H.264 인코더 등록명 검출 */
        break;
    }
}
GstElement *enc = gst_element_factory_make(enc_name, "enc");
```

이 swap 으로 1080p30 까지 부담 없이 가능 + 배터리 친화 — **§4.6 S1 완성**.

### 12.12 회귀 테스트 (Phase 2 완료 후 매번)

- [ ] 5초 녹화 → 정상 mp4
- [ ] 30초 녹화 → 정상 mp4
- [ ] 5분 녹화 → 파일 크기 합리적, 정상 mp4
- [ ] 녹화 중 home 버튼 → 자동 stop, mp4 정상
- [ ] 녹화 중 화면 회전 → preview 만 회전, 녹화 끊김 없음 (선택)
- [ ] 연속 녹화 5회 → 모두 정상 mp4
- [ ] `ffprobe` 가 frame count / duration / codec 정상 보고
- [ ] VLC, MX Player, Android 기본 갤러리에서 재생 확인


참고: 관련 프로젝트 파일
------------------------

- `app/src/main/jni/ahc2src/` — 카메라 소스 element
- `app/src/main/jni/ahc2sink/` — 카메라 싱크 element
- `app/src/main/jni/common/gstahc2protocol.h` — surface-bypass 프로토콜 정의 (인코더용으로 확장 예정)
- `app/src/main/jni/Android.mk` — GStreamer plugin 목록
- `README.md` — 프로젝트 개요와 파이프라인
- `BUILD_AND_DEPLOY.md` — 빌드/배포 절차


참고: 외부 자료 / 선행 작업
---------------------------

- GStreamer MR #4115 (`aimagereader` 브랜치) — androidmedia 디코더 NDK 포팅
- UBports 포럼 "An NDK based rendering path to gstreamer androidmedia plugin"
- gst-plugins-bad `sys/androidmedia/` — Java/JNI 버전 reference 구현
- FFmpeg `libavcodec/mediacodec*.c` — NDK 직접 호출 clean reference
- Chromium `media/gpu/android/` — production-quality NDK consumer
- fadden bigflake mediacodec 페이지 — MediaCodec 모델 표준 해설
- google/grafika — Java MediaCodec + Surface 예제 모음
