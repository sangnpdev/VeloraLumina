# Hệ thống animation của VeloraLumina

Tài liệu này mô tả toàn bộ cách VeloraLumina tạo animation "mượt như macOS": nguyên tắc, kiến trúc luồng, toán học của
engine, dòng thời gian từng chuyển cảnh, các thông số mặc định, cách đo và những lỗi đã gặp. Mục tiêu: một lập trình viên
chưa đọc code vẫn dựng lại được một hệ thống tương đương, trên dự án này hoặc trên một dự án khác.

Mọi đường dẫn đều tính từ gốc repo. Quyết định gốc nằm trong `docs/decisions/` (ADR-002, 004, 011, 012, 013, 014); tài liệu
này gom chúng lại theo góc nhìn animation. Số liệu hiệu năng chỉ trích từ các ADR và `benchmarks/results/`, không ước lượng.

---

## 1. Tóm tắt trong một trang

1. **Một engine duy nhất, dạng đóng (closed form).** Mỗi giá trị là một hàm của thời gian tuyệt đối: `value(now)`. Không
   tích phân từng frame, nên kết quả giống hệt ở 60, 120 hay 240 Hz (`src/animation/animation.h`).
2. **Spring giữ vận tốc khi đổi đích.** Mở rồi đóng ngay, hoặc kéo giữa chừng, đều đổi hướng không giật
   (`AnimatedValue::springTo`).
3. **Một luồng compositor sở hữu mọi thứ của overview.** Thumbnail DWM, thiết bị D3D11 và DirectComposition sống trên một
   luồng riêng chạy theo nhịp đồng hồ compositor của Windows, ưu tiên MMCSS. Luồng UI chỉ gửi lệnh
   (`src/rendering/compositor_thread.cpp`).
4. **Mỗi frame chỉ đặt thuộc tính.** Chữ, vòng focus, wallpaper được vẽ sẵn trước khi đồng hồ chạy; trong lúc chuyển động
   chỉ đặt offset, transform, opacity rồi `Commit()` một lần.
5. **Đồng hồ bắt đầu sau khi chuẩn bị xong.** Tạo thumbnail, chờ DWM nhận commit đầu, rồi mới khởi động spring. Nếu không,
   các frame đầu bị mất và card "nhảy".
6. **Không làm gì khi đứng yên.** Luồng compositor chặn trên một event; luồng nhịp cho chrome (`frame_pacer`) cũng vậy.
   Không timer, không polling.
7. **Frame đầu và frame cuối phải giống hệt màn hình thật.** Card nằm đúng chỗ cửa sổ, wallpaper "trần" che cửa sổ thật,
   veil tái tạo Focus Dimmer. Mọi thay đổi độ sáng đều là một đường cong liên tục, không bao giờ bật/tắt.
8. **Đo bằng thống kê của DWM, không bằng vòng lặp của mình.** Vòng lặp chạy đủ 240 Hz không có nghĩa là DWM hiển thị đủ
   240 Hz (`presented_pct` trong benchmark).

---

## 2. Nguyên tắc thiết kế (bắt buộc)

Những quy tắc này đến từ lỗi thật đã đo được. Vi phạm một quy tắc thường làm mất frame hoặc gây giật thấy bằng mắt.

| Quy tắc | Lý do | Nguồn |
|---|---|---|
| Chỉ dùng `mc::anim` để animate | Hai engine song song sẽ lệch nhịp nhau, khó tắt đồng thời khi Reduced Motion | AGENTS.md, ADR-002 |
| Không tích phân từng frame | Phụ thuộc tần số quét, sai số cộng dồn | ADR-002 |
| Đổi đích bằng `springTo` từ trạng thái hiện tại | Khởi động lại từ một rect lưu sẵn sẽ mất vận tốc, gây giật | AGENTS.md |
| Không vẽ gì khi card đang chạy | Một label từng tốn tới 28 ms | ADR-012 |
| Khởi động đồng hồ sau khi chuẩn bị | Trước đây mất 25–37 ms đầu của chuyển động | ADR-011 |
| Opacity đặt lên từng picture, không lên cả layer | Một group đang fade buộc DWM blend vào texture to bằng màn hình, mỗi frame | ADR-013 |
| Giữ preview (thumbnail visual) giữa các lần mở | Tạo thumbnail visual tốn frame của DWM | ADR-013 |
| Chỉ gửi `WM_CLOSE` sau khi card đã fade | Cửa sổ bị hủy không còn hình, card sẽ chớp | ADR-014 |
| Luồng compositor dưới MMCSS | Windows từng ngắt luồng tới 52 ms | ADR-012 |
| Khi đang chạy, chỉ chờ đồng hồ compositor, không chờ cả input | Chuột 1000 Hz đánh thức vòng lặp giữa hai lần quét | ADR-012 |
| Không `SetTimer` cho animation chrome | Timer tick ~64 Hz, lệch pha với màn hình | AGENTS.md, `frame_pacer.h` |
| Đơn vị pixel vật lý ở mọi nơi | Process là Per-Monitor-V2; quy đổi sang logical gây lệch nửa pixel | AGENTS.md |
| Reduced Motion: fade tại chỗ thay vì di chuyển | Tôn trọng cài đặt "Animation effects" của Windows | ADR-004 |

---

## 3. Kiến trúc luồng

```
 Luồng UI (App, cửa sổ overlay)                 Luồng compositor (CompositorThread)
 ──────────────────────────────                 ───────────────────────────────────
 Win+Tab / hotkey / cử chỉ                      chờ event (idle, 0 % CPU)
   │                                               │
   ├─ enumerate cửa sổ, tính layout                │
   ├─ comp_.enter(cards, backdrops, ...) ───────► hàng đợi lệnh
   │                                               ├─ tạo thumbnail, label (chuẩn bị)
   │                                               ├─ Commit + WaitForCommitCompletion
   │                                               ├─ khởi động spring (start_ = now)
   │                                               └─ vòng: DCompositionWaitForCompositorClock
   │                                                        → handle(lệnh) → applyFrame(now) → Commit
   │◄──────────────────────── kMsgEnterDone ───────┘
   ├─ hover / kéo / cuộn → comp_.focus/drag/scrub ─► (mỗi lệnh xử lý ở frame kế)
   ├─ comp_.exit(selected) ───────────────────────►  ... → kMsgExitDone
   └─ ẩn overlay
```

- **Luồng compositor** (`src/rendering/compositor_thread.cpp`): sở hữu mọi `HTHUMBNAIL`, thiết bị D3D11, thiết bị DComp,
  `SceneRenderer`. Luồng UI không bao giờ gọi API thumbnail hay DComp.
- **Hàng đợi lệnh**: `post(Command)` khóa mutex, đẩy lệnh, `SetEvent(wake_)`. Mỗi lệnh mang `postedAt` để đo độ trễ tới frame
  đầu.
- **Vòng lặp** (`CompositorThread::run`):
  - Khi `kind_ == None`: `WaitForSingleObject(wake_, INFINITE)`. Không frame, không CPU.
  - Khi đang có chuyển cảnh: `DCompositionWaitForCompositorClock(0, nullptr, 100)` (Windows 11, lấy bằng `GetProcAddress`;
    nếu thiếu thì `DwmFlush`). Timeout 100 ms dành cho màn hình đang tắt.
  - Mỗi vòng: lấy hết lệnh, `handle()` từng lệnh với `nowSec()`, rồi `applyFrame(nowSec())`.
- **MMCSS**: `AvSetMmThreadCharacteristicsW(L"DisplayPostProcessing")` + `AVRT_PRIORITY_HIGH`. Không tốn gì khi luồng đang
  chặn.
- **Đồng hồ**: `QueryPerformanceCounter`, giây dạng `double`. Mọi `AnimatedValue` của một luồng dùng chung đồng hồ này.
- **Loại chuyển cảnh** (`TransitionKind`): `Enter`, `Exit`, `Relayout`, `Interaction`. Chỉ `Enter`, `Exit`, `Relayout` mới
  khởi động lại đồng hồ đo (`start_`); hover giữa lúc mở không làm vậy.
- **Kết thúc**: khi mọi giá trị `settled(now)`, luồng gửi `kMsgEnterDone` hoặc `kMsgExitDone` cho luồng UI rồi quay về chặn.

Chrome nhỏ (menu tiling, chấm traffic light, Control Center, Focus Dimmer) chạy trên luồng UI, nhịp bằng `frame_pacer`
(mục 6).

---

## 4. Engine animation (`src/animation/`)

Module thuần, không `<windows.h>`, có unit test trong `tests/unit_tests.cpp`. Có thể chép nguyên sang dự án khác.

### 4.1 `CubicBezier` – easing có thời lượng

Giống `cubic-bezier()` của CSS: P0 = (0,0), P3 = (1,1), hai điểm điều khiển `(x1,y1)`, `(x2,y2)`.

- Với tiến độ thời gian `x ∈ [0,1]`, tìm tham số `t` sao cho `Bx(t) = x` bằng Newton (8 vòng, sai số 1e-7), lùi về chia đôi
  (60 vòng) nếu đạo hàm quá nhỏ. Trả về `By(t)`.
- `B(t) = 3(1−t)²t·p1 + 3(1−t)t²·p2 + t³`.

Easing có sẵn (`anim::easing`):

| Tên | Điểm điều khiển | Dùng cho |
|---|---|---|
| `linear` | 0, 0, 1, 1 | — |
| `easeIn` | 0.42, 0, 1, 1 | — |
| `easeOut` | 0, 0, 0.58, 1 | hover/press của chrome, đóng menu |
| `easeInOut` | 0.42, 0, 0.58, 1 | backdrop tối dần khi thoát, Focus Dimmer tắt |
| `emphasized` | 0.2, 0, 0, 1 | backdrop khi mở, chuyển desktop, mở menu, Focus Dimmer bật |

`emphasized` là đường cong "khởi động nhanh, hạ cánh dài và mềm" – cảm giác macOS chủ yếu đến từ nó.

### 4.2 `Spring` – dao động tắt dần, giải tích

Tham số (`SpringParams`): `stiffness` k, `dampingRatio` ζ, `mass` m, `initialVelocity` (vận tốc phóng thêm, đơn vị "cả
quãng đường mỗi giây").

Đặt `ω0 = √(k/m)`, độ lệch `d(t) = x(t) − to`, `d(0) = d0 = from − to`, `d'(0) = v0`:

- **Dưới tắt (ζ < 1)**: `d = e^(−ζω0·t)·(a·cos(ωd·t) + b·sin(ωd·t))`, với `ωd = ω0·√(1−ζ²)`, `a = d0`, `b = (v0 + ζω0·d0)/ωd`.
- **Tắt tới hạn (ζ = 1)**: `d = (a + b·t)·e^(−ω0·t)`, với `a = d0`, `b = v0 + ω0·d0`.
- **Quá tắt (ζ > 1)**: `d = a·e^(r1·t) + b·e^(r2·t)`, `r1,2 = −ω0(ζ ∓ √(ζ²−1))`, `b = (v0 − r1·d0)/(r2 − r1)`, `a = d0 − b`.

Vận tốc là đạo hàm giải tích của các biểu thức trên.

**Thời gian dừng (settle time)** không lấy mẫu dày:

1. Lấy cận trên từ đường bao suy giảm: thời điểm `|A|·e^(−rate·t) < eps` cho vị trí và `< 10·eps` cho vận tốc.
2. Cận này an toàn nhưng có thể trễ tới ~1.8 lần. Lùi từ cận về theo bước 1 ms tới mẫu cuối còn ngoài dung sai. Nhiều nhất
   vài trăm phép tính, nên đổi đích cho mọi card cùng lúc vẫn rẻ.
3. Giới hạn cứng 60 s cho tham số suy biến.

`eps` theo đơn vị của giá trị: 0.25 px cho vị trí (nửa pixel từng thấy "tích" ở bước cuối), `1/512` cho opacity (nửa bước
8-bit).

### 4.3 `AnimatedValue` – giá trị đổi đích được bất kỳ lúc nào

Trạng thái: `from_` (giá trị lúc `start_`), `start_`, và một trong ba chuyển động: `Rest{velocity}`, `Spring`, `Timed`.

| Hàm | Hành vi |
|---|---|
| `jump(v, velocity = 0)` | Đặt ngay giá trị. Vận tốc chưa áp dụng, lần `springTo` kế tiếp sẽ phóng với nó (thả tay sau cử chỉ). |
| `springTo(target, now, p, eps, delay = 0)` | Lấy `cur = value(now)`, `v = velocity(now) + p.initialVelocity·(target − cur)`, tạo Spring mới từ `cur`. Có delay thì phóng từ trạng thái nghỉ. |
| `easeTo(target, now, duration, bez, delay = 0)` | Bézier từ giá trị hiện tại; không mang vận tốc. |
| `value(now)`, `velocity(now)`, `target()`, `settled(now)` | Thuần đọc, tính dạng đóng. |

Điểm mấu chốt: **vị trí và vận tốc liên tục khi đổi đích**. Đây là lý do overview đổi hướng không giật khi mở rồi đóng
ngay (unit test `animated_value_retarget_preserves_velocity`).

### 4.4 `VisualMotion` – một hình chữ nhật bay

Bốn kênh `AnimatedValue`: tâm x, tâm y, **một** hệ số scale, opacity. Kích thước gốc `baseW × baseH` cố định tỉ lệ khung.

- Một kênh scale thay vì rộng + cao riêng: hai spring khởi động với vận tốc khác nhau sẽ làm méo tỉ lệ (ADR-002).
- `springTo(rect, opacity, now, spring, delay)`, `easeTo(...)`, `jump(...)` áp cho cả bốn kênh. Chỉ chiều rộng của `rect`
  quyết định scale.
- `grab(a, b, p, opacity, now)` + `scrub(a, b, p, pVelocity, opacity, keep)`: cử chỉ "bắt" card ở bất cứ đâu, ghi lại độ lệch
  khỏi đường thẳng `a → b`, rồi đặt card trên đường đó theo tiến độ ngón tay với vận tốc `dp/dt`. `keep` giảm độ lệch về 0
  trong 1/4 quãng cử chỉ (`kJoinTravel = 0.25`).

### 4.5 Trợ giúp

- `staggerDelay(i, n, step, maxTotal)`: trễ của card thứ `i`, tổng trải không quá `maxTotal`. Mặc định `step = 0` (mọi card
  chạy cùng lúc như macOS).
- `parallaxOffset(progress, distance, depth)`: `−progress·distance·depth`.
- `rubberBand(x, lo, hi, range)`: vượt biên bị cản: `range·(1 − 1/(over·0.55/range + 1))`, tiệm cận `range` nhưng không vượt.

### 4.6 `GestureTracker` – cử chỉ (`gesture.h/.cpp`)

- `begin/update(t, raw)`: lưu mẫu trong 100 ms gần nhất. Tiến độ hiển thị = `rubberBand(raw, 0, 1, range)`.
- `velocity()`: hệ số góc bình phương tối thiểu trên cửa sổ 100 ms; bỏ qua nếu các mẫu dồn trong < 5 ms (tin nhắn bị kẹt hàng
  đợi); kẹp ±12 tiến độ/giây.
- `release(projection, heading)`: chiếu vị trí `projection` giây về trước (`raw + v·projection`). Không có `heading`: qua
  0.5 thì commit. Có `heading` (cử chỉ bắt một chuyển cảnh đang chạy): vẫn đi tiếp theo hướng cũ trừ khi ngón tay rõ ràng
  đi ngược (`kPullBack = 0.15`).
- Khi thả: giá trị `jump` tới vị trí ngón tay kèm vận tốc ngón tay, rồi `springTo` đích bằng `gesture.spring`. Spring tiếp
  nối chuyển động của ngón tay, không đứt quãng.

---

## 5. Kết xuất: DirectComposition + thumbnail visual

### 5.1 Cây visual (`src/rendering/scene_renderer.*`)

Từ dưới lên:

| Layer | Nội dung |
|---|---|
| `backdropLayer_` | Mỗi màn hình: `bare` (wallpaper không tối, cắt theo work area), `outgoing`/`incoming` (wallpaper đã tối/blur, dùng chung một surface để crossfade khi chuyển desktop) |
| `focusLayer_` | Vòng focus + bóng mềm của card đang hover |
| `labelLayer_` | Icon + tiêu đề dưới mỗi card |
| `trafficLayer_` | Ba chấm đỏ/vàng/xanh của card đang focus |
| `stripLayer_` | Dải desktop phía trên, vòng chọn tile |
| `cardLayer_` | Thumbnail visual của cửa sổ; veil của Focus Dimmer cũng nằm ở đây |
| `controlLayer_` | Nút đóng của card |

- Nội dung tĩnh được rasterize bằng Direct2D vào `IDCompositionSurface` **một lần khi nó thay đổi**. Mỗi frame chỉ gọi
  `SetOffsetX/Y`, `SetTransform`, `SetOpacity`, `SetVisible`.
- Backdrop render ở nửa độ phân giải (`kBackdropScale = 0.5`) với overscan hai bên cho parallax.
- Picture có opacity 0 bị `SetVisible(FALSE)` để DWM khỏi tính.
- Strip dùng `DCOMPOSITION_OPACITY_MODE_MULTIPLY` để fade từng phần thay vì cả group.
- Label di chuyển theo sub-pixel nhưng **đáp** ở pixel nguyên tại vị trí nghỉ (chữ sắc): offset = vị trí hiện tại + phần lẻ
  làm tròn của vị trí nghỉ (`SceneRenderer::placeLabel`).

### 5.2 Thumbnail là composition visual (ADR-011)

`DwmpCreateSharedThumbnailVisual` (export không tên, ordinal 147 của `dwmapi.dll`, chỉ trên build trong allow-list 26200)
trả thumbnail sống dưới dạng visual DComp. Lợi ích đo được: mọi card di chuyển trong **một** `Commit()`, ở vị trí sub-pixel.

| Cửa sổ | Frame hiển thị, thumbnail thường | Frame hiển thị, visual |
|---|---|---|
| 5 | 68.1 % | 99.1 % |
| 10 | 52.9 % | 99.2 % |
| 20 | 35.9 % | 99.2 % |

(ADR-011, `benchmarks/results/smoothness/`.) Thumbnail DWM thường vẫn là fallback cho từng card; nó luôn được DWM vẽ trên
mọi visual, nên không xen được lớp nào lên trên.

### 5.3 Giữ preview giữa các lần mở (ADR-013)

Khi overview đóng, thumbnail visual ở lại, ẩn (opacity 0), lần mở sau dùng lại (`kept_`). Chỉ tạo lại khi cửa sổ đổi kích
thước hoặc kích thước DWM báo thay đổi. Label cũng được "đỗ" ngoài màn hình (`parked_`) để khỏi vẽ lại chữ.

---

## 6. Nhịp cho chrome trên luồng UI: `frame_pacer`

`src/rendering/frame_pacer.*` là `requestAnimationFrame` cho cửa sổ layered (menu tiling, chấm traffic light, Control
Center, Focus Dimmer).

- Một luồng phụ cho cả app. Không ai xin frame thì chặn trên event.
- Khi có người xin: chờ `DCompositionWaitForCompositorClock` (hoặc `DwmFlush`), rồi `PostMessage(kMsgFrame)` **một lần** cho mỗi
  cửa sổ đã xin.
- Cửa sổ vẽ trong handler `kMsgFrame` và tự xin frame tiếp nếu còn thứ đang chạy.

Khuôn mẫu chuẩn (xem `TilingMenu::schedule/animate`, `EdgePoc::scheduleAnimation/animate`, `FocusDimmer::fadeTo/tick`):

```cpp
void Widget::animTo(anim::AnimatedValue& v, double target, double sec, anim::CubicBezier bez) {
    if (motionOn()) v.easeTo(target, now(), sec, bez);   // Reduced Motion: nhảy ngay
    else v.jump(target);
}
void Widget::schedule() {
    if (animating_) return;
    animating_ = true;
    frame_pacer::request(hwnd_);                         // chỉ xin khi có thứ chuyển động
}
void Widget::onFrame() {                                 // case frame_pacer::kMsgFrame
    const double t = now();
    render(t);                                           // đọc value(t) của mọi AnimatedValue
    if (allSettled(t)) animating_ = false;
    else frame_pacer::request(hwnd_);
}
```

Thời lượng chrome hiện tại: menu tiling mở 0.17 s (`emphasized`), đóng 0.12 s (`easeOut`), hover 0.12 s, nhấn 0.08 s;
chấm traffic light hover 0.12 s, nhấn 0.09 s, chuyển active/inactive 0.12 s (`easeInOut`). Hành động **không bao giờ chờ**
animation: chọn layout tiling thì đóng menu và tile ngay.

---

## 7. Dòng thời gian từng chuyển cảnh của overview

Ký hiệu: `presence` ∈ [0,1] là mức hiện diện của backdrop, strip và label (0 ẩn, 1 hiện); `bare` là opacity của wallpaper
trần che cửa sổ thật; `veil` là lớp đen thay Focus Dimmer.

### 7.1 Mở (Enter)

Luồng UI (`App::open`):

1. `previous_ = GetForegroundWindow()`, enumerate cửa sổ, tính layout (`plan()`), nội dung strip.
2. Quyết định Focus Dimmer (mục 8).
3. Hiện overlay `HWND_TOPMOST`, `SetForegroundWindow(overlay_)`.
4. `comp_.enter(cards, backdrops, strip, reducedMotion, bareAreas = workAreas(), veilBelow, veil)`.

Luồng compositor (`handle(Cmd::Enter)`):

1. **Chuẩn bị** – chưa chạy đồng hồ:
   - Dựng backdrop, strip (đã decode sẵn từ `prepare()` lúc khởi động, không decode lúc mở).
   - Tạo hoặc dùng lại thumbnail, từ cửa sổ dưới cùng lên (để thứ tự xếp chồng đúng). Tạo label (chữ chỉ vẽ ở đây).
   - Đặt mọi thumbnail **đúng chỗ cửa sổ thật**, opacity 1, rồi `Commit()` + `WaitForCommitCompletion`. DWM cần vài lần quét
     để nạp thumbnail mới; trong lúc đó card trùng khít cửa sổ nên frame trễ không thấy được.
2. **Khởi động** – `now = nowSec()`:
   - Mỗi card: `motion.jump(real, 1.0)` rồi `springTo(overview, 1.0, now, entranceSpring, stagger)`.
   - Card của cửa sổ minimized: bắt đầu ở slot thu nhỏ `minimizedStartScale` (0.85), opacity 0, spring tới slot.
   - `presence.easeTo(1, dimInDuration = 0.28 s, emphasized)`.
   - `bare.jump(1)`: wallpaper trần hiện ngay trong work area, vì card đã che cửa sổ của nó. Không còn thấy cửa sổ hai lần
     (bản thật ở chỗ cũ + card đang bay).
3. **Mỗi frame** (`applyFrame`): đặt rect + opacity cho từng thumbnail, label (`opacity × presence`), backdrop
   (`placeBackdrop(presence, …, bare)`), veil (`veil × (1 − presence)`), strip, rồi `Commit()`.
   - Trong `placeBackdrop`: `bare` chỉ hiện khi `presence < 1`; wallpaper tối hiện với opacity `presence` đè lên. Ở
     `presence = 1` backdrop tối, mờ đục, che hết.
4. Mọi thứ `settled` → `kMsgEnterDone`.

### 7.2 Thoát (Exit)

Luồng UI (`App::close`):

1. Kích hoạt cửa sổ được chọn **ngay** (nó đã nằm trên cùng dưới overlay khi card hạ cánh). Cửa sổ minimized thì khôi phục
   ở cuối, để tránh animation khôi phục của hệ thống giữa chừng.
2. Quyết định Focus Dimmer (mục 8), `comp_.exit(selected, fromGesture, veil)`.

Luồng compositor (`handle(Cmd::Exit)`):

1. Card nào cũng `springTo(real, 1.0, exitSpring)` (cử chỉ thì dùng `gestureSpring`); card của cửa sổ minimized (trừ cửa sổ
   được chọn) thu về 0.85 và mờ về 0.
2. Đưa thumbnail về thứ tự xếp chồng thật; card được chọn lên trên cùng.
3. `presence.easeTo(0, dimOutDuration = 0.22 s, easeInOut)`; vòng focus cũng mờ theo.
4. Khi **mọi** card còn cách cửa sổ của nó < 12 px (`kLandedDistance`): `bare.easeTo(0, 0.09 s)`. Cửa sổ thật (kèm bóng đổ)
   hiện lại mềm mại.
5. Xong: thumbnail về opacity 0 và cất vào `kept_`, label đỗ, `Commit()`, `trim()`, gửi `kMsgExitDone`.

Luồng UI nhận `kMsgExitDone`: ẩn overlay, bật lại hook, Effects, Focus Dimmer.

### 7.3 Relayout (cửa sổ mới, cửa sổ đóng, đổi layout)

Cùng nhánh code với Enter (`Cmd::Relayout`). Card đã có tiếp tục từ vị trí và vận tốc hiện tại (`c.motion = old->motion`,
rồi `settle` bằng spring). Card mới mọc từ slot thu nhỏ. Card biến mất co về 82 % và mờ trong 0.2 s (`kVanishScale`,
`kVanishDuration`).

### 7.4 Chuyển desktop

- Trượt ngay khi có yêu cầu, không chờ shell báo (ADR-019). Card và backdrop theo **một** giá trị `deskPage_`, tính bằng số
  desktop: lò xo tới hạn, đi được 99 % sau `desktopDuration = 0.45 s`. Đổi hướng giữa chừng giữ nguyên vị trí và vận tốc.
- Card bị cắt ở mép màn hình của nó, không mờ đi. Preview mới được tạo xong rồi đồng hồ mới chạy.
- Click vào tile: card của desktop đích trượt thẳng tới vị trí thật của cửa sổ trong lúc overview đóng; hình cuối được giữ
  tới khi shell báo đã chuyển.
- `Ctrl+Win+←/→` ngoài overview (ADR-020, tắt mặc định): như click tile, nhưng card xuất phát ngay trên cửa sổ thật.
- Lần chuyển không do app gây ra (tạo/xóa desktop, phím tắt của Windows): app không trượt, vì shell đã kéo cả màn hình.
- Backdrop crossfade với parallax: cái cũ trôi `−dir·overscan·q`, cái mới trôi vào từ `+dir` và mờ dần lên. **Cái cũ giữ mờ
  đục** để cửa sổ thật không lộ ra giữa chừng.
- Vòng chọn trên strip spring tới tile mới (`hoverSpring`).
- Cử chỉ ngang: một bước mỗi lần vuốt (240 đơn vị wheel), khóa 300 ms.

### 7.5 Hover, focus, Quick Look, lọc

- Hover: card focus spring tới `hoverScale = 1.03` (`hoverSpring`), vòng + bóng mờ lên; các card khác về nghỉ.
- Quick Look (`Space`): card phóng tới kích thước thật hoặc lớn nhất vừa màn hình; các card khác mờ còn 15 %. Thumbnail được
  đăng ký lại để lên trên cùng (DWM vẽ thumbnail theo thứ tự đăng ký).
- Lọc khi gõ: card không khớp mờ còn 0.18.
- Nút đóng của card: mọc ra và mờ vào/ra bằng `exitSpring`.

### 7.6 Kéo card (ADR-012)

- Vị trí card khóa theo chuột; kích thước, opacity và độ lệch lúc nhấc lên là spring, nên không nhảy khi nhấc hay khi chỗ mới
  khác cỡ.
- Vận tốc card trung bình trong ~30 ms; khi thả, spring khởi động với vận tốc đó (kẹp 4000 px/s).
- Các card khác nhường chỗ sau khi chuột ở yên trên một chỗ 70 ms.

### 7.7 Cuộn để đóng (cử chỉ)

- Cuộn dọc: tiến độ = quãng cuộn / 600 đơn vị (5 nấc wheel), có rubber band 0.15.
- Bắt đầu cử chỉ giữa lúc mở/đóng: lấy tiến độ hiện tại của card (`exitProgress()`), không phải từ overview mở sẵn.
- 140 ms không có input = nhấc tay → `release()` quyết định đóng hay ở lại → `close(..., fromGesture)` hoặc `cancelScrub()`.
- Overview đang đóng chỉ kéo lại được nếu chính cử chỉ cuộn đã đóng nó.

### 7.8 Đóng cửa sổ từ overview (ADR-014)

Card co về 82 % và mờ trong 200 ms; `WM_CLOSE` gửi sau 210 ms (cửa sổ còn hình tới lúc đó). Đặt
`DWMWA_TRANSITIONS_FORCEDISABLED` để Windows không chạy hiệu ứng đóng riêng ở kích thước thật.

---

## 8. Chuyển cảnh với Focus Dimmer (veil)

Focus Dimmer (`src/app/focus_dimmer.*`) là một cửa sổ layered đen, click-through, đặt ngay sau cửa sổ đang focus, opacity
mặc định 0.28. Nó fade bằng `AnimatedValue` + `frame_pacer` (bật: `emphasized`, tắt: `easeInOut`, ~0.22 s).

### 8.1 Vấn đề

Dimmer và overview là hai cửa sổ trên hai luồng. Khi mở, frame đầu của overview phủ wallpaper trần (không tối) và các card
sáng lên trên dimmer: nền **bật sáng ngay** rồi mới tối dần theo backdrop. Khi thoát thì ngược lại. Hai lớp không thể khớp
nhịp, nhìn như bật tắt đèn.

### 8.2 Giải pháp: overview tự đóng vai dimmer

Overview vẽ một **veil**: bề mặt đen 8×8 kéo giãn (nearest neighbor, border hard) phủ từng work area, nằm trong
`cardLayer_` **ngay dưới** card của cửa sổ đang được dimmer làm sáng. Mọi thứ dưới nó (wallpaper trần, backdrop, label,
strip, các card phía sau) bị tối như dimmer; card đó và các card phía trên (cửa sổ always-on-top) vẫn sáng.

Opacity mỗi frame: `veil × (1 − presence)` – cùng đồng hồ, cùng easing với backdrop, không có animation thứ hai.

**Mở** (`App::open`):

1. Nếu overview dùng được veil (có bare areas, không Reduced Motion, có thumbnail visual), lấy `veil = độ tối dimmer đang hiển
   thị` và `veilBelow = previous_`. Nếu không: dimmer fade ra như cũ.
2. Dimmer **giữ nguyên**, nằm dưới overlay, cho tới khi frame đầu của overview che nó. Nó được ẩn (tức thì, vì đã bị che) khi
   nhận `kMsgEnterDone`.
3. Lúc chuẩn bị, card nằm dưới card sáng có opacity `1/255`: gần như vô hình, để cửa sổ thật đang bị dimmer làm tối hiện qua
   thay vì một ảnh sáng; nhưng vẫn khác 0 để DWM nạp nó.
4. Frame đầu: bare + veil + card = giống hệt màn hình trước đó. Sau đó veil tan dần khi backdrop đến.

**Thoát** (`App::close`):

1. Nếu dimmer sẽ làm tối sau cửa sổ được chọn: `veil = opacity của dimmer`, ẩn dimmer ngay (overview đang che nó).
2. Veil tăng dần tới đúng độ tối của dimmer khi backdrop rời đi, và giữ nguyên trong lúc wallpaper trần mờ đi.
3. Khi xong, compositor **không** ẩn thumbnail (nếu ẩn, cửa sổ được chọn sẽ bị veil làm tối một thoáng).
4. Luồng UI: bật dimmer tức thì sau cửa sổ được chọn → ẩn overlay → `comp_.clearVeil()` (tắt veil, ẩn thumbnail đã cất).

Thứ tự ở bước 4 quan trọng: dimmer phải lên trước khi overlay xuống, nếu không màn hình sáng lên một khoảnh khắc.

**Mở lại giữa lúc thoát**: veil đang lên, dimmer đang ẩn → lần mở dùng `veil = opacity của dimmer` để veil liên tục.

Trường hợp vẫn dùng cách fade cũ: App Exposé, Reduced Motion, không có thumbnail visual, cửa sổ được chọn đang minimized hoặc
bị dimmer bỏ qua (toàn màn hình, tool window).

Test: `focus_dimmer_veil_dims_all_but_the_lit_window` trong `tests/integration_tests.cpp`.

### 8.3 Bài học tổng quát

Khi hai hệ thống hiển thị cùng một hiệu ứng (ở đây: độ tối), **đừng cross-fade hai cửa sổ khác luồng**. Cho một hệ thống
tái tạo chính xác trạng thái của hệ thống kia ở frame đầu/cuối, rồi chỉ chuyển giao khi bên nhận đang bị che hoàn toàn.

---

## 9. Thông số mặc định

Nguồn: `src/config/animation_config.h`, `resources/config.default.json`. Người dùng đổi được qua JSON; file có lỗi bị từ
chối toàn bộ.

| Nhóm | Khóa JSON | Mặc định |
|---|---|---|
| Mở | `entrance.spring` | k = 420, ζ = 0.94, m = 1, v0 = 0 |
| | `entrance.staggerStep` / `staggerMax` | 0 s / 0.08 s |
| | `entrance.minimizedStartScale` | 0.85 |
| Thoát + relayout | `exit.spring` | k = 700, ζ = 0.94, m = 1 |
| Backdrop | `dim.opacity` | 0.55 |
| | `dim.inDuration` / `inEasing` | 0.28 s / `emphasized` |
| | `dim.outDuration` / `outEasing` | 0.22 s / `easeInOut` |
| Hover | `hover.scale` / `hover.spring` | 1.03 / k = 420, ζ = 0.8 |
| Chuyển desktop | `desktopTransition.duration` / `easing` (chỉ khi giảm chuyển động) / `parallax` | 0.45 s / `emphasized` / 0.25 |
| Cử chỉ | `gesture.rubberBand` / `projection` / `spring` | 0.15 / 0.15 s / k = 300, ζ = 0.9 |
| Blur | `blur.enabled` / `intensity` | false / 0 |
| Focus Dimmer | `focusDimmer.opacity` | 0.28 (0.05–0.75) |

Hằng số trong code (`compositor_thread.cpp`, `app.cpp`):

| Hằng | Giá trị | Ý nghĩa |
|---|---|---|
| `kPositionEps` (VisualMotion) | 0.25 px | dung sai dừng của vị trí |
| `kAlphaEps` | 1/512 | dung sai dừng của opacity |
| `kBareOut` | 0.09 s | wallpaper trần nhường chỗ cửa sổ thật |
| `kLandedDistance` | 12 px | card đủ gần để cửa sổ thật hiện lại |
| `kVanishDuration` / `kVanishScale` | 0.2 s / 0.82 | card biến mất |
| `kQuickLookOthers` | 0.15 | opacity các card khác khi Quick Look |
| `kDragOpacity` | 0.85 | card đang kéo |
| `kMaxThrow` | 4000 px/s | vận tốc tối đa khi thả card |
| `kJoinTravel` | 0.25 | quãng cử chỉ để card bị bắt nhập lại đường đi |
| `kScrubTravel` | 600 | đơn vị wheel cho một lần cuộn đầy |
| `kUnderVeil` | 1/255 | card dưới veil lúc chuẩn bị |

Gợi ý tinh chỉnh: spring thoát cứng hơn mở (700 vs 420) để đóng nhanh, dứt khoát; ζ ≈ 0.94 gần tới hạn nên hầu như không
vọt lố; hover ζ = 0.8 cho chút nảy nhẹ.

---

## 10. Reduced Motion

Đọc `SPI_GETCLIENTAREAANIMATION` ở **mỗi lần mở** (người dùng có thể đổi lúc app đang chạy).

- Card fade tại chỗ (dùng thời lượng `dim`), không bay; không wallpaper trần.
- Chuyển desktop: fade, không trượt, không parallax.
- Cử chỉ vẫn theo ngón tay nhưng chỉ đổi opacity.
- Chrome: mọi `animTo` nhảy thẳng tới đích.

---

## 11. Đo đạc

Lệnh:

```powershell
scripts\build.ps1                                                   # build + unit test
build\Release\integration_tests.exe build\Release\mc_testwin.exe    # DWM thật
benchmarks\run-phase1.ps1                                           # số liệu hiệu năng
benchmarks\run-phase1.ps1 -RealWindows -McArgs '--bench-rearrange'  # cửa sổ thật + kéo card
```

`benchmarks/results/<run>/frames_<N>.csv` có mỗi frame: `kind`, `t_ms`, `interval_ms`, `work_ms`, `latency_ms`,
`presented`, `refreshes`, `present_gap_max_ms`, `present_gap_at_ms`. `summary.csv` tổng hợp `fps_mean`, `presented_pct`,
`present_gap_max_ms`, CPU, RAM, bộ nhớ GPU.

- **`presented_pct`** (từ `DCompositionGetTargetStatistics`): tỉ lệ lần quét có frame mới trên màn hình bận nhất. Đây là chỉ số
  "mượt" thật. Vòng lặp của mình chạy đủ nhịp không chứng minh gì.
- **`present_gap_max_ms`**: khoảng trống dài nhất DWM không hiện gì; `present_gap_at_ms` cho biết nó xảy ra lúc nào (ADR-013
  tìm ra nguyên nhân nhờ cột này).
- **`latency_ms`** của frame đầu: từ lệnh tới frame đầu.
- `--bench-chrome`: `frame_pacer` ghi số frame DWM đã hiện cho mỗi đợt animation chrome vào `mc.log`.
- So sánh hai phiên bản: chạy xen kẽ nhiều lần; số liệu trên cửa sổ thật phụ thuộc chương trình khác đang làm gì.

Tham chiếu (ADR-013, 17 cửa sổ thật, 240 Hz + 120 Hz, Radeon 780M): hiển thị 99.2 % khi mở, 97.9 % khi đóng, khoảng trống dài
nhất 12.5 ms, frame đầu trung bình 8.2 ms.

---

## 12. Những lỗi đã gặp và cách sửa

| Triệu chứng | Nguyên nhân | Cách sửa |
|---|---|---|
| Mở rồi đóng ngay bị giật | Đường cong mới bắt đầu với vận tốc 0 | `AnimatedValue` giữ vận tốc khi đổi đích (ADR-002) |
| Tỉ lệ card méo khi bị ngắt | Rộng và cao là hai spring riêng | Một kênh scale (ADR-002) |
| Vòng lặp 240 Hz nhưng nhìn không mượt, 36 % frame | Mỗi card một lần `DwmUpdateThumbnailProperties` mỗi frame, pixel nguyên | Thumbnail visual, một Commit (ADR-011) |
| Card nhảy ở đầu | Đồng hồ chạy trong lúc DWM còn nạp thumbnail | Đồng hồ khởi động sau `WaitForCommitCompletion` (ADR-011) |
| Thỉnh thoảng một frame 7–28 ms | Vẽ label trong lúc chuyển động | Vẽ trước, giữ cho lần sau (ADR-012) |
| Trễ tới 52 ms | Windows ngắt luồng | MMCSS (ADR-012) |
| Khoảng trống 46–108 ms khi mở | Tạo thumbnail mới, fade cả layer lớn | Giữ preview, opacity trên picture (ADR-013) |
| Thấy cửa sổ hai lần khi card bay | Cửa sổ thật còn ở chỗ cũ dưới backdrop đang fade | Wallpaper trần (ADR-013) |
| Card chớp khi đóng cửa sổ | Cửa sổ bị hủy mất hình | Fade trước, `WM_CLOSE` sau (ADR-014) |
| Chuyển desktop đứng 120 ms | Decode wallpaper 4K mỗi lần | Decode trước, cache (ADR-004) |
| Nhãn "rung" | Nhãn pixel nguyên dưới card sub-pixel | Nhãn sub-pixel, đáp pixel nguyên (ADR-012) |
| Sáng/tối như bật đèn khi mở/đóng với Focus Dimmer | Hai cửa sổ hai luồng cross-fade | Veil trong overview (mục 8) |

---

## 13. Dựng lại ở dự án khác: danh sách việc

Theo thứ tự; mỗi bước nên có test trước khi sang bước sau.

1. **Engine thuần**: chép `animation.h/.cpp`, `visual_motion.h`, `gesture.h/.cpp` (không phụ thuộc Win32). Viết unit test: Bézier
   đầu mút và đơn điệu, spring hội tụ và khớp tích phân số, `settleTime` không sớm, đổi đích giữ vận tốc.
2. **Một đồng hồ**: QPC theo giây (`double`). Mọi giá trị đọc `value(now)` với cùng `now` trong một frame.
3. **Luồng render riêng** sở hữu mọi tài nguyên GPU/compositor; luồng UI chỉ gửi lệnh qua hàng đợi + event. Idle = chặn.
4. **Nhịp theo compositor**: `DCompositionWaitForCompositorClock` (fallback `DwmFlush`), MMCSS `DisplayPostProcessing`. Khi đang
   chạy, không thức dậy vì input.
5. **Cây visual DComp**: vẽ nội dung tĩnh bằng D2D vào surface khi nó đổi; mỗi frame chỉ transform/opacity; một `Commit()`.
6. **Chuẩn bị rồi mới chạy**: tạo tài nguyên, đặt mọi thứ ở trạng thái đầu giống hệt màn hình thật, commit, chờ, rồi `start_ = now`.
7. **Frame đầu = màn hình thật, frame cuối = màn hình thật**: card trùng cửa sổ, wallpaper trần che cửa sổ thật, mọi lớp phủ khác
   (như dimmer) được tái tạo bên trong.
8. **Chrome nhỏ** dùng một `frame_pacer` chung: xin frame chỉ khi có thứ chuyển động.
9. **Reduced Motion**: một nhánh nhảy/fade tại chỗ cho mọi animation.
10. **Benchmark** đọc thống kê present của DWM; so sánh xen kẽ.

Nếu dự án khác dùng nền tảng khác (macOS Core Animation, web, game engine), các ý 1, 2, 6, 7, 9 vẫn giữ nguyên; các ý 3–5, 8
thay bằng tương đương của nền tảng (ví dụ `CADisplayLink`, `requestAnimationFrame`).

---

## 14. Bản đồ file

| File | Vai trò |
|---|---|
| `src/animation/animation.h/.cpp` | Bézier, Spring, Curve, AnimatedValue, stagger, parallax, rubber band |
| `src/animation/visual_motion.h` | Hình chữ nhật bay (x, y, scale, opacity) + bắt bởi cử chỉ |
| `src/animation/gesture.h/.cpp` | Theo dõi cử chỉ, vận tốc, quyết định khi thả |
| `src/config/animation_config.h/.cpp` | Thông số, đọc/ghi JSON, kiểm tra hợp lệ |
| `resources/config.default.json` | Giá trị mặc định |
| `src/rendering/compositor_thread.h/.cpp` | Luồng compositor, lệnh, dòng thời gian Enter/Exit/Relayout/Scrub, veil |
| `src/rendering/scene_renderer.h/.cpp` | Cây visual DComp, backdrop, bare, veil, label, focus, strip |
| `src/rendering/frame_pacer.h/.cpp` | Nhịp frame cho chrome trên luồng UI |
| `src/preview/thumbnail.h/.cpp` | Thumbnail DWM hoặc composition visual |
| `src/app/app.cpp` | Mở/đóng overview, cử chỉ cuộn, phối hợp Focus Dimmer |
| `src/app/focus_dimmer.h/.cpp` | Focus Dimmer |
| `src/app/tiling_menu.cpp`, `src/app/edge_poc.cpp`, `src/app/control_center_window.cpp` | Animation chrome |
| `tests/unit_tests.cpp` | `bezier_*`, `spring_*`, `animated_value_*`, `gesture_*`, `visual_motion_*`, `stagger_delay`, `parallax_offset` |
| `tests/integration_tests.cpp` | DWM thật: wallpaper trần, cử chỉ, preview giữ lại, veil, mất thiết bị GPU |
| `benchmarks/run-phase1.ps1` | Đo hiệu năng |
