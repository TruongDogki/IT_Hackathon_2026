# ĐỀ CƯƠNG NGHIÊN CỨU (PROPOSAL) — IT HACKATHON 2026

**Tên giải pháp (dự kiến):** **HFPR-Nest** — Hệ thống Lập Sơ đồ Cắt Vải 2D theo Chiến lược *Xếp Phân Tầng Ưu Tiên Mảnh Lớn, Thu Hồi Tiến Bộ & Tái Sắp Xếp* (*Hierarchical Frontier-Eviction, Progressive Rollback & Rearrange*)

**Bài toán:** Vòng loại Cuộc thi IT Hackathon 2026 — Tối ưu hóa lập sơ đồ cắt vải 2D (2D Irregular Multi-Set Marker Making)

**Thông tin đội thi:** *(Điền tên đội, trưởng nhóm & danh sách 3–5 thành viên trước khi nộp)*

---

## 1. Đặt vấn đề & Phân tích dữ liệu thực tế

### 1.1. Tóm tắt bài toán
Cho tấm vải hình chữ nhật kích thước cố định $L = 6000\text{ mm}$, $W = 1500\text{ mm}$ ($S_{\text{vải}} = 9{,}000{,}000\text{ mm}^2$) và một bộ sản phẩm gồm $K$ loại mảnh rập ($K \le 30$, tổng $\sum_{i=1}^K q_i \le 40$ mảnh/bộ). Mỗi mảnh là đa giác đơn (3–256 đỉnh, có thể lõm, không lỗ) hoặc hình tròn ($r \ge 1\text{ mm}$).

- **Mục tiêu chính:** Tối đa hóa số bộ hoàn chỉnh $n$, tương đương tối thiểu hóa diện tích vải thừa:
  $$\text{WA} = L \times W - n \times A_{\text{bộ}} \quad (\text{mm}^2)$$
- **Mục tiêu phụ (khi chênh lệch $\text{WA} < 0{,}01\text{ mm}^2$):** Tối thiểu hóa thời gian chạy (giới hạn cứng $\le 120\text{ giây/bộ test}$, chạy hoàn toàn offline).
- **Ràng buộc hình học nghiêm ngặt:**
  - Chỉ xoay $\theta \in [0, 2\pi)$ và tịnh tiến $T$, **cấm lật gương** (rigid transformation, sai số khớp đỉnh $\le 10^{-6}\text{ mm}$).
  - Toàn bộ mảnh nằm trong $[0, L] \times [0, W]$ (được chạm mép).
  - Khoảng cách Euclid nhỏ nhất giữa **mọi cặp mảnh bất kỳ** $\ge g = 1\text{ mm}$ (cho phép lồng vào phần lõm của mảnh khác).
  - Mỗi `set_id` phải đủ mọi loại mảnh đúng số lượng `quantity`; không yêu cầu các mảnh cùng `set_id` phải nằm gần nhau.

### 1.2. Kết quả phân tích thực nghiệm trên 1.000 bộ rập huấn luyện
Khảo sát toàn bộ 1.000 file (`set_000000.json` – `set_000999.json`) do Ban Tổ chức cung cấp cho thấy đặc trưng hình học rất rõ rệt của ngành may:

| Chỉ số thống kê (trên 1.000 bộ rập huấn luyện) | Giá trị đo được | Hàm ý thiết kế thuật toán |
| --- | --- | --- |
| Số loại mảnh / bộ ($K$) | 6 – 16 loại | Số tầng phân cấp ít, rất thuận lợi xử lý từng tầng |
| Tổng số mảnh / bộ ($\sum q_i$) | 9 – 40 mảnh | Tổng số mảnh cần xếp mỗi bài test thường từ 100 – 700 mảnh |
| Số đỉnh / đa giác | 4 – 96 đỉnh (0 hình tròn trong tập train) | Cần tối ưu va chạm vector + vẫn hỗ trợ đầy đủ hình tròn cho test ẩn |
| Cận trên lý thuyết $N_{\text{upper}} = \lfloor \frac{LW}{A_{\text{bộ}}} \rfloor$ | 6 – 44 bộ (TB: **22,51 bộ**) | Khoảng tìm kiếm $n$ hẹp, có thể chặn trên chặt ngay từ đầu |
| Tỉ lệ lấp đầy khung bao TB ($\text{Area}/\text{BBox}$) | **76,74%** | ~23,3% diện tích khung bao là phần lõm/vát $\Rightarrow$ bắt buộc lồng đa giác thật |
| Hao hụt diện tích lý thuyết do khe cắt $g = 1\text{ mm}$ | TB **1,61%** | Cận trên hiệu dụng $N_{\text{upper}}^{\text{eff}}$ chặt hơn cận diện tích thô |
| **Tỉ trọng diện tích Top 1 loại mảnh ($q_1 A_1 / A_{\text{bộ}}$)** | **35,75%** | Một loại mảnh lớn nhất đã định hình trên 1/3 tấm vải |
| **Tỉ trọng diện tích Top 2 loại mảnh** | **57,98%** | 2 loại lớn nhất chiếm gần 60% tổng diện tích |
| **Tỉ trọng diện tích Top 3 loại mảnh** | **72,49%** | **3 loại lớn nhất quyết định cấu trúc bộ khung; 7–13 loại nhỏ còn lại chủ yếu lấp khe trống!** |

> **Nhận xét cốt lõi:** Quy luật phân bố Pareto (Top 3 loại mảnh chiếm **72,49%** tổng diện tích) là cơ sở thực nghiệm trực tiếp chứng minh rằng việc **ưu tiên định hình bộ khung từ mảnh lớn nhất rồi cân bằng tiến bộ các mảnh nhỏ hơn** hoàn toàn khớp với cấu trúc tự nhiên của bài toán cắt rập may mặc.

---

## 2. Ý tưởng cốt lõi: Thuật toán HFPR (Hierarchical Frontier-Eviction, Progressive Rollback & Rearrange)

### 2.1. Hạn chế của cách tiếp cận truyền thống (Binary Search từ đầu)
Cách làm phổ biến nhất cho bài toán đa bộ là tìm kiếm nhị phân theo số bộ $n \in [1, N_{\text{upper}}]$, ở mỗi lần thử lại xóa trắng tấm vải và xếp lại từ đầu. Cách này có 2 điểm yếu lớn:
1. **Lãng phí thời gian tính toán:** Mỗi lần thử $n$ không đạt (infeasible) tốn rất nhiều thời gian quét toàn tấm vải trước khi phát hiện thất bại, rồi bỏ toàn bộ trạng thái đã xếp.
2. **Thiếu tính thích nghi cục bộ:** Khi chỉ thiếu một ít chỗ cho mảnh thứ $k$, thay vì điều chỉnh cục bộ vùng biên và dồn nén lại, hệ thống phải phá bỏ hoàn toàn bố cục đang rất tốt của các mảnh lớn.

### 2.2. Luồng tư duy thuật toán HFPR
Thay vì phá bỏ và làm lại từ đầu, **HFPR** duy trì **một trạng thái tấm vải sống (live layout)** và tiến hóa theo 4 pha liên kết chặt chẽ:

1. **Pha 0 — Tiền xử lý & Xếp hạng phân tầng ($P_1, P_2, \dots, P_K$):**
   - Sắp xếp các loại mảnh theo **độ khó hình học giảm dần** (ưu tiên diện tích có trọng số theo bộ $q_i \cdot A_i$ kết hợp kích thước biên lớn nhất $\max(w_i, h_i)$).
   - Tính cận trên hiệu dụng chặt có xét khe dao cắt $g = 1\text{ mm}$:
     $$A_i^{\text{eff}} = A_i + \frac{g}{2}\cdot \text{Perim}(P_i) + \frac{\pi g^2}{4}, \qquad N_{\text{init}} = \left\lfloor \frac{L \cdot W}{\sum_{i=1}^K q_i A_i^{\text{eff}}} \right\rfloor$$
2. **Pha 1 — Gieo khung mảnh lớn nhất ($P_1$) & Neo bộ hoàn chỉnh đầu tiên:**
   - Xếp tối đa $n \le N_{\text{init}}$ bộ mảnh lớn nhất $P_1$ (tức $n \cdot q_1$ mảnh) lên tấm vải theo hướng nén chặt về phía trái-dưới (Left-Bottom) để định hình bộ khung chính.
   - **Ưu tiên hoàn thành 1 bộ đầu tiên (First-Set Anchor):** Kiểm tra và đặt thử các mảnh còn lại ($P_2, \dots, P_K$) cho ít nhất **1 bộ hoàn chỉnh** ngay sau khi gieo khung (nếu $n$ bộ $P_1$ chiếm kín khiến ngay cả 1 bộ đầu tiên chưa khép được, lập tức thu hồi bớt biên phải của $P_1$ cho đến khi hoàn thành ít nhất 1 bộ). Điều này đảm bảo thuật toán có tính **Anytime** — sớm có nghiệm hợp lệ $n_{\text{best}} \ge 1$, không bao giờ bị điểm 0 do hết giờ.
3. **Pha 2 — Cân bằng từng tầng & Thu hồi tiến bộ (Progressive Rollback) với $k = 2, 3, \dots, K$:**
   - Tại tầng $k$, mục tiêu là xếp đủ $n \cdot q_k$ mảnh loại $P_k$ để số bộ ở tầng $k$ bằng đúng số bộ $n$ hiện có ở các tầng $1 \dots k-1$.
   - **Trường hợp đủ chỗ:** Xếp đủ $n \cdot q_k$ mảnh $\Rightarrow$ chuyển sang Pha 3 (Rearrange & Thử mở rộng).
   - **Trường hợp không đủ chỗ:**
     - **Thu hồi có chiến lược (Frontier Eviction):** Gỡ bỏ đúng **1 lát bộ** ($q_1$ mảnh của $P_1$, đồng thời gỡ tương ứng $q_2$ mảnh của $P_2$, ..., $q_{k-1}$ mảnh của $P_{k-1}$) ưu tiên các mảnh nằm ở **biên phải (lớn nhất theo $x_{\max}$)** hoặc vùng có mật độ vải thừa cục bộ cao nhất, hạ mục tiêu $n \leftarrow n - 1$.
     - **Dồn nén cục bộ (Local Compaction):** Trượt các mảnh lân cận về trái-dưới để gom khoảng trống rời rạc thành vùng trống liên thông, sau đó tiếp tục xếp phần còn thiếu của $P_k$ cho đến khi cân bằng $\text{sets}(P_k) = \text{sets}(P_{k-1}) = \dots = \text{sets}(P_1) = n$.
4. **Pha 3 — Tái sắp xếp & Thăm dò tăng bộ (Rearrange & Upward Re-Insertion Probe):**
   - Sau khi đã cân bằng tầng $1 \dots k$ ở mức $n$ bộ, thực hiện **Rearrange**:
     - Nén đa hướng (*Multi-direction Compaction*: trượt trái $\rightarrow$ xuống $\rightarrow$ chéo $\rightarrow$ xoay vi chỉnh $\pm \Delta\theta$).
     - *Ruin-and-Recreate* cục bộ ở vùng biên phải (gỡ 10–20% mảnh biên và xếp lại theo thứ tự/góc mới để giảm chiều dài chiếm dụng $X_{\max}$).
   - **Thăm dò chèn ngược lên ($n \to n + 1$):** Nếu sau Rearrange chiều dài chiếm dụng $X_{\max}$ giảm đáng kể (dư diện tích vùng phải đủ chứa thêm $\ge 1$ bộ của tầng $1 \dots k$), thử chèn bổ sung 1 lát bộ gồm $(P_1, P_2, \dots, P_k)$:
     - Nếu chèn thành công **đủ cả $P_1 \dots P_k$**: cập nhật $n \leftarrow n + 1$ và ghi nhận bố cục mới.
     - Nếu không thành công: hoàn nguyên về trạng thái trước thăm dò (không tốn công làm hỏng bố cục đã nén chặt).
   - Lặp Pha 2–3 cho tới tầng cuối $k = K$. Khi hoàn thành cả $K$ tầng, ghi nhận nghiệm hợp lệ $n_{\text{best}} = n$, rồi tận dụng quỹ thời gian còn lại (trong giới hạn 120s) chạy vòng lặp **Global Rearrange + Upward Probe** để cố gắng nhích thêm $n_{\text{best}} + 1, n_{\text{best}} + 2, \dots$.

### 2.3. Sơ đồ khối luồng xử lý HFPR

```mermaid
flowchart TD
    A["Đầu vào JSON (L, W, K loại mảnh)"] --> B["Pha 0: Sắp xếp mảnh theo độ khó giảm dần & tính cận trên N_init"]
    B --> C["Pha 1: Xếp N_init lát bộ mảnh lớn nhất P_1"]
    C --> D["Neo bộ hoàn chỉnh đầu tiên (kiểm tra tính khả thi n >= 1)"]
    D --> E["Bắt đầu tầng k = 2 .. K"]
    E --> F{"Xếp thêm mảnh P_k đủ n lát bộ?"}
    F -- "Đủ chỗ" --> H["Pha 3: Rearrange (Nén đa hướng & Ruin-Recreate biên phải)"]
    F -- "Hết chỗ" --> G["Thu hồi 1 lát bộ biên phải (P_1 .. P_{k-1}), giảm n = n - 1 + Dồn nén cục bộ"]
    G --> F
    H --> I{"Thăm dò chèn ngược lên n + 1 lát bộ (P_1 .. P_k)?"}
    I -- "Thành công" --> J["Cập nhật n = n + 1 (có giới hạn ngân sách lặp)"]
    J --> K{"k < K?"}
    I -- "Không vừa" --> K
    K -- "Còn tầng kế tiếp" --> E
    K -- "Đã đủ cả K tầng" --> L["Lưu nghiệm hợp lệ n_best & Kiểm định Vector 100%"]
    L --> M{"Còn quỹ thời gian (< 110s) & n_best < N_upper?"}
    M -- "Có" --> N["Global Rearrange + Thử chèn thêm 1 bộ hoàn chỉnh mới"]
    N -- "Cải thiện được" --> L
    N -- "Hết cải thiện / Hết giờ" --> O["Xuất file JSON lời giải (tọa độ 9 chữ số thập phân)"]
    M -- "Không" --> O
```

---

## 3. Phân tích phản biện & Xử lý các điểm mù hình học (Edge Cases)

Để thuật toán không chỉ đúng về trực giác mà còn **chặt chẽ về mặt toán học và chạy ổn định trên mọi bộ test ẩn**, đội thi đã nhận diện và xử lý trước 5 điểm mù quan trọng của tư duy ban đầu:

| # | Điểm mù / Giả định rủi ro | Ví dụ phản chứng hoặc hệ quả | Giải pháp khắc phục trong HFPR |
| --- | --- | --- | --- |
| **1** | *"Bỏ 1 mảnh lớn hơn $P_1$ thì chắc chắn nhét vừa 1 mảnh nhỏ hơn $P_2$"* | **Diện tích lớn hơn không đồng nghĩa chứa được về mặt hình học:** bỏ 1 mảnh vuông $200\times 200$ ($40{,}000\text{ mm}^2$) tạo ra hốc $200\times 200$ vẫn không nhét vừa 1 thanh dài $500\times 20$ ($10{,}000\text{ mm}^2$). | **(a) Thu hồi tại biên phải (Frontier Eviction):** ưu tiên gỡ mảnh $P_1$ ở rìa phải ($x_{\max}$ lớn nhất) để mở ra khoảng không liên thông rộng rãi thay vì hốc kín giữa tấm vải.<br>**(b) Kết hợp Local Compaction** để gộp các khoảng trống nhỏ thành vùng trống liên tục. |
| **2** | Hệ số số lượng `quantity` ($q_i > 1$) không đồng đều giữa các loại mảnh | Ví dụ `set_000000.json`: `piece1` có $q_1 = 2$ ($A = 59{,}753$), còn `piece4` có $q_4 = 4$ ($A = 26{,}349$). Bỏ 1 mảnh đơn lẻ làm lệch tỉ lệ bộ. | Chuẩn hóa đơn vị thu hồi theo **1 lát bộ (set-slice)**: hạ $n \to n - 1$ sẽ gỡ đúng $q_j$ mảnh ở mỗi tầng $j \in [1, k-1]$. Sắp xếp tầng ưu tiên theo diện tích có trọng số $q_i \cdot A_i$ kết hợp đường kính hình học. |
| **3** | Ở tầng $k \ge 3$, nếu chỉ xóa $P_1$ mà giữ nguyên $P_2 \dots P_{k-1}$ | Xuất hiện mảnh thừa "mồ côi" (ví dụ còn $n-1$ bộ $P_1$ nhưng vẫn giữ $n$ bộ $P_2$), vừa không tăng được số bộ hoàn chỉnh vừa chiếm chỗ vô ích của $P_3$. | Khi thu hồi ở tầng $k$, **thu hồi đồng bộ 1 lát bộ ở toàn bộ các tầng trước $P_1, P_2, \dots, P_{k-1}$**, giải phóng ngay lượng diện tích $\sum_{j=1}^{k-1} q_j A_j$ và giữ bất biến cân bằng ở mọi thời điểm. |
| **4** | Gieo $P_1$ tới kịch trần tấm vải ngay từ Pha 1 | Trên `set_000000`, xếp riêng `piece1` có thể nhét tới ~60 bộ, trong khi cả bộ tối đa chỉ đạt $\le 35$ bộ $\Rightarrow$ tốn công xóa 25 lần vô ích. | Chặn ngay số lượng gieo ban đầu bằng cận trên hiệu dụng $N_{\text{init}} \le \min(N_{\text{upper}}^{\text{eff}}, N_{\text{fit}}(P_1))$. |
| **5** | Nguy cơ lặp vô hạn giữa **Thu hồi ($n \to n-1$)** và **Chèn lại ($n-1 \to n$)** | Nếu tầng $k$ thu hồi xuống $n-1$, Rearrange rồi chèn ngược lên $n$, sau đó lại rơi vào vòng lặp ở tầng sau. | Áp dụng **ngân sách thử mở rộng có giới hạn** (tối đa $R_{\max}$ lần thăm dò tăng bộ mỗi tầng) và chỉ chấp nhận trạng thái Rearrange khi chiều dài biên $X_{\max}$ giảm thực sự hoặc đặt được đủ cả $k$ tầng. |

---

## 4. Kiến trúc kỹ thuật & Tích hợp hình học chính xác + AI

### 4.1. Động cơ hình học 2 lớp (Hybrid Fast-Filter + Exact Vector Engine)
Để vừa đạt mật độ xếp cao vừa chạy cực nhanh trong giới hạn 2 phút (ngôn ngữ lõi **C++20** biên dịch `-O3`, chạy hoàn toàn offline):
1. **Lớp lọc tốc độ cao (Bitset Raster / No-Fit Polygon — NFP):**
   - Dùng lưới bitset 64-bit (độ phân giải $1\text{–}2\text{ mm}$, gọn trong L2 Cache) và/hoặc **No-Fit Polygon (NFP)** với biên bù $g/2$ để loại 99,5% vị trí va chạm trong vài nano-giây và tìm trực tiếp các điểm tiếp xúc khít trên biên NFP (cho phép mảnh lõm như `piece4` lồng sâu vào nhau).
   - Thử tập góc xoay đa dạng (góc cơ sở mỗi $15^\circ$ + góc tối thiểu khung bao riêng của từng mảnh + góc ghép cặp đối xứng $180^\circ$ cho các mảnh thuôn/lõm).
2. **Lớp tinh chỉnh & kiểm định hình học vector chính xác (Exact Vector Geometry):**
   - Mọi vị trí ứng viên đều được kiểm tra bằng khoảng cách Euclid vector chính xác (cạnh-cạnh, điểm-trong-đa-giác, hình tròn-đa-giác, hình tròn-hình tròn) với **biên an toàn $g_{\text{safe}} = 1{,}005\text{ mm}$** (dư $5000\times$ so với dung sai $\varepsilon = 10^{-6}\text{ mm}$ của checker) và lùi biên vải $0{,}002\text{ mm}$.
   - Tinh chỉnh vị trí bằng tìm kiếm nhị phân đa hướng (trượt trái/xuống/chéo) tới độ chính xác $0{,}01\text{ mm}$.
   - Tọa độ đầu ra tính trực tiếp từ công thức phép quay cứng $Q_i = T + \text{Rot}(\theta)\cdot P_i$ theo đúng thứ tự đỉnh gốc và xuất 9 chữ số thập phân $\Rightarrow$ sai số biến dạng thực tế $< 10^{-9}\text{ mm}$.

### 4.2. Ứng dụng AI/ML phù hợp (Offline Lightweight Guidance)
Thay vì dùng AI cồng kềnh khó chạy trong 2 phút, đội ứng dụng Machine Learning gọn nhẹ huấn luyện trước trên **1.000 bộ rập huấn luyện** và nhúng trọng số chạy hoàn toàn offline:
- **Mô hình dự đoán Thứ tự & Góc xoay tiềm năng (Orientation & Pairing Scorer):** Từ các đặc trưng hình học bất biến (tỉ lệ lõm, diện tích/chu vi, tỷ lệ khung bao, góc cạnh dài nhất), mô hình xếp hạng trước Top-$m$ góc xoay và các cặp mảnh dễ lồng khớp (ví dụ 2 mảnh `piece4` xoay $0^\circ$–$180^\circ$ thành 1 khối *meta-piece* đặc hơn, tăng độ đầy từ ~63% lên >80%).
- **Học chính sách chọn mảnh thu hồi (Learned Eviction Heuristic):** Học trọng số kết hợp giữa tọa độ biên phải $x_{\max}$, độ lãng phí vùng lân cận (*local void ratio*) và số mảnh kề cận để chọn đúng lát bộ cần gỡ ở Pha 2 giúp mở ra diện tích hữu ích lớn nhất.

### 4.3. Kiến trúc sẵn sàng mở rộng cho Vòng Chung kết
Theo thể lệ, sản phẩm Vòng Chung kết bắt buộc kế thừa từ Vòng loại và phát triển thêm. Do đó, hệ thống được tách thành 4 module độc lập:
1. `core-geometry`: Thư viện hình học vector (đa giác lõm, hình tròn, NFP, checker độc lập).
2. `hfpr-solver`: Động cơ tối ưu HFPR với giao diện ràng buộc mở (*Constraint Plugin*) — dễ dàng bổ sung yêu cầu thực tế ngành may ở Vòng Chung kết như: giới hạn góc xoay theo canh sợi vải (*grainline* $0^\circ/180^\circ$), né vùng vải lỗi (*fabric defects*), ghép nhiều cỡ size S/M/L/XL theo tỉ lệ đơn hàng, hoặc nhiều khổ/cuộn vải.
3. `offline-ml-guide`: Module chấm điểm góc xoay & ghép cặp chạy hoàn toàn cục bộ.
4. `visualizer-ui`: Giao diện Web/SVG hiển thị trực tiếp **từng pha Seeding $\rightarrow$ Rollback $\rightarrow$ Rearrange $\rightarrow$ Re-insert**, thống kê WA, tỉ lệ sử dụng vải, và cho phép kỹ thuật viên kiểm tra/can thiệp thủ công.

---

## 5. Kết quả thử nghiệm bước đầu (Proof of Concept)

Đội đã xây dựng bộ kiểm định vector độc lập bám sát 100% đặc tả checker của đề (khớp phép quay số phức + trung bình đỉnh, kiểm tra biên vải, kiểm tra khoảng cách mọi cặp mảnh, kiểm tra đủ bộ) và chạy thử nghiệm phiên bản sơ khai trên `data/train/set_000000.json`:

- **Thông số đầu vào:** 6 loại mảnh, 12 mảnh/bộ, $A_{\text{bộ}} = 250{,}928{,}31\text{ mm}^2$, cận trên lý thuyết $N_{\text{upper}} = 35$ bộ.
- **Kết quả baseline sơ khai (chưa có NFP, chưa có ghép cặp meta-piece & Rearrange HFPR):**
  - Hợp lệ (`valid`): **100% hợp lệ (0 lỗi)**
  - Số bộ hoàn chỉnh: **$n = 27$ bộ** (324 mảnh)
  - Diện tích vải thừa: **$\text{WA} = 2{,}224{,}935{,}61\text{ mm}^2$**
  - Tỉ lệ sử dụng vải: **75,28%**
  - Sai số phép biến đổi cứng tối đa: **$7{,}62 \times 10^{-10}\text{ mm}$** ($\ll 10^{-6}\text{ mm}$)
  - Khe cắt nhỏ nhất thực đo trên toàn bộ 52.326 cặp mảnh: **$1{,}00501\text{ mm}$** ($\ge 1{,}0\text{ mm}$)
- **Mục tiêu sau khi hoàn thiện thuật toán HFPR + NFP + Meta-piece Pairing:**
  - Nâng tỉ lệ sử dụng vải trung bình trên tập 1.000 file huấn luyện từ ~75% lên **82% – 88%+** (tăng thêm +2 đến +4 bộ/tấm vải trên nhiều bộ rập lõm như `set_000000`).
  - Rút ngắn thời gian chạy trung bình xuống **< 5–15 giây/bộ test** (dư biên độ an toàn rất lớn so với giới hạn 120 giây).

---

## 6. Giá trị ứng dụng & Tuân thủ AI có trách nhiệm

- **Giá trị thực tiễn cho ngành dệt may (PPJ Group):** Trong sản xuất may mặc quy mô lớn, nguyên phụ liệu vải chiếm 50–70% giá thành sản phẩm. Cải thiện tỉ lệ sử dụng vải thêm 3–5% nhờ tự động hóa lập sơ đồ cắt giúp giảm trực tiếp hàng chục tấn vải phế liệu mỗi năm, rút ngắn thời gian giác sơ đồ từ hàng giờ xuống vài giây và dễ tích hợp vào dây chuyền CAD/CAM cắt tự động.
- **Tuân thủ Luật Trí tuệ nhân tạo 134/2025/QH15 & Quy định cuộc thi:**
  - Chạy hoàn toàn **offline**, không truy cập mạng, không nhận diện/hardcode bộ test.
  - Chỉ sử dụng dữ liệu hợp pháp do BTC/NTT cung cấp; không thu thập dữ liệu cá nhân hay scraping trái phép.
  - Công bố rõ ràng thành phần AI (gắn nhãn phần dự đoán heuristic vs. phần tối ưu hình học xác định) và thiết kế cơ chế **giám sát, can thiệp của con người** (kỹ thuật viên duyệt/chỉnh sửa sơ đồ cắt trước khi đưa xuống máy cắt).
  - Khai báo đầy đủ, trung thực các công cụ AI và thư viện mã nguồn mở (giấy phép MIT/Apache-2.0) theo đúng Điều 10 & Điều 22 Thể lệ.

---

## 7. Kế hoạch triển khai

| Giai đoạn | Thời gian | Hạng mục chính | Đầu ra (Deliverables) |
| --- | --- | --- | --- |
| **1. Hoàn thiện Proposal & Core Checker** | 11/12 – 13/12/2026 | Chốt đề cương; hoàn thiện checker vector độc lập (đa giác lõm + hình tròn) và bộ benchmark trên 100–1.000 file train | `Proposal.md`, Exact Checker, Benchmark Harness |
| **2. Hiện thực HFPR v1 (C++20)** | 14/12 – 16/12/2026 | Cài đặt đầy đủ 4 pha HFPR (Seeding, First-Set Anchor, Frontier Eviction đồng bộ, Local Compaction & Upward Probe) | Solver HFPR v1, báo cáo so sánh vs. Binary Search |
| **3. Tăng tốc & Tối ưu chất lượng** | 17/12 – 19/12/2026 | Tích hợp NFP / Meta-piece Pairing (ghép cặp mảnh lõm), Ruin-and-Recreate biên phải và mô hình ML offline chọn góc xoay | Solver HFPR v2 (mục tiêu >82–88% util, <15s/test) |
| **4. Đóng gói & Nộp Vòng loại** | 20/12/2026 | Kiểm thử hồi quy trên 1.000 file train (đảm bảo 0% lỗi checker, 0% timeout), hoàn thiện tài liệu & nộp hồ sơ trước 23:59 | Sản phẩm Vòng loại + Hồ sơ đăng ký hoàn chỉnh |
| **5. Chuẩn bị Vòng Chung kết** | 22/12 – 27/12/2026 | Chuẩn bị kiến trúc mở rộng cho yêu cầu phát triển thêm; phát triển UI trực quan hóa, slide (≤12 trang), video demo (≤3 phút) trong 24+ giờ thi | Sản phẩm hoàn chỉnh Chung kết + Bản thuyết trình |
