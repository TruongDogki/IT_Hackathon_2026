| ĐOÀN TRƯỜNG ĐẠI HỌC QUỐC TẾ<br>**BAN CHẤP HÀNH ĐOÀN**<br>**KHOA CÔNG NGHỆ THÔNG TIN**<br>**\*\*\*** | **ĐOÀN TNCS HỒ CHÍ MINH**<br>*TP. Hồ Chí Minh, ngày 02 tháng 12 năm 2026* |
| :---: | :---: |

# ĐỀ THI CHÍNH THỨC — VÒNG LOẠI CUỘC THI “IT HACKATHON 2026”

*(Ban hành kèm theo Kế hoạch 08-KH/ĐTN-CNTT ngày 30/11/2026 Ban Thường vụ Đoàn Khoa Công nghệ Thông tin)*

## Lưu ý

- Dựa theo chất lượng sản phẩm Vòng loại, Ban Giám khảo sẽ chọn sản phẩm tham dự Vòng Chung kết.
- Sản phẩm Vòng Chung kết bắt buộc là sản phẩm kế thừa từ Vòng loại và phát triển thêm. Phần yêu cầu “phát triển thêm” sẽ được công bố trước khi bắt đầu Vòng Chung kết.

## Đề bài

Bài toán mô phỏng khâu lập sơ đồ cắt vải trong ngành may. Cho một tấm vải hình chữ nhật có chiều dài L và chiều rộng W (đơn vị milimét, số nguyên). Một "bộ" sản phẩm gồm nhiều loại mảnh rập, loại nào cũng có số lượng cố định trong một bộ. Mỗi mảnh là một đa giác đơn (các cạnh không tự cắt nhau, có thể lõm, không có lỗ) hoặc một hình tròn. Yêu cầu là xếp được nhiều bộ hoàn chỉnh nhất lên một tấm vải với diện tích vải thừa là nhỏ nhất.

Gọi n là số bộ xếp được của 1 bộ rập trên tấm vải, A bộ là tổng diện tích các mảnh của một bộ (mm²). Diện tích vải thừa WA (Waste Area) = L × W − n × A bộ (mm²). Vì A bộ cố định nên WA nhỏ nhất khi n lớn nhất, tức là không thể xếp thêm được bộ nào nữa. Hai giá trị WA chênh nhau dưới 0,01 mm² được coi là bằng nhau.

## Xếp hạng

Lời giải có WA nhỏ nhất thắng; nếu WA bằng nhau thì lời giải chạy nhanh hơn thắng. Cách đo thời gian chạy sẽ được công bố sau. Xếp hạng chung được tính theo mục "Công bố và chấm điểm" ở cuối đề.

Mỗi mảnh được xoay một góc bất kỳ từ 0° đến dưới 360° (tức từ 0 đến dưới 2π rad) và đặt ở vị trí bất kỳ, không được lật. Vì vậy các mảnh đối xứng như thân áo trái và thân áo phải là hai loại mảnh khác nhau, mỗi loại xuất hiện trong dữ liệu như một loại mảnh riêng. Mảnh phải nằm trọn trong tấm vải; chạm mép vải được phép. Hai mảnh bất kỳ phải cách nhau ít nhất g = 1 mm (khe dao cắt); khe này không áp dụng giữa mảnh và mép vải. Không được xếp bộ dở dang: mỗi bộ trong lời giải phải có đủ mọi loại mảnh với đúng số lượng.

Thí sinh nộp tọa độ sau cùng: với mỗi mảnh đã đặt, ghi vị trí cuối cùng của từng đỉnh trên tấm vải (hình tròn: vị trí cuối cùng của tâm). Không cần ghi góc xoay. Checker chỉ cần thấy các đỉnh nộp chính là đa giác đầu vào sau một phép xoay và một phép dời.

Chương trình chấm (checker) kiểm tra mọi ràng buộc và trả về: lời giải có hợp lệ không, n, WA (mm²), tỉ lệ sử dụng vải (= n × A bộ ÷ (L × W), từ 0 đến 1) và danh sách lỗi, bắt buộc phải đủ tất cả các đỉnh của 1 mảnh, thiếu 1 đỉnh coi như bộ đó không tính. Số bộ cuối cùng được ghi nhận là số bộ sau khi đã trừ các bộ bị vi phạm. Danh sách mảnh rỗng vẫn hợp lệ, cho n = 0 và WA = L × W (đây là kết quả tối ưu khi không có bộ nào xếp vừa tấm vải).

## Quy ước hình học và cách checker kiểm tra

- **Hệ tọa độ:** trục x hướng sang phải theo chiều dài L, trục y hướng lên theo chiều rộng W, gốc (0, 0) ở góc dưới-trái của tấm vải. Góc quay dương là ngược chiều kim đồng hồ.
- **Bản sao cứng (xoay và dời, không lật):** với một mảnh có các đỉnh đầu vào P1 ... Pm, các đỉnh Q1 ... Qm mà thí sinh nộp phải có cùng số lượng và cùng thứ tự, và tồn tại một góc θ và một vectơ dời T sao cho Qi = T + Rot(θ) · Pi, với Rot(θ) = [[cos θ, −sin θ], [sin θ, cos θ]]. Xoay quanh điểm nào cũng được, vì xoay quanh một điểm bất kỳ rồi dời cho cùng loại kết quả. Nếu nghĩ theo cách "xoay quanh trọng tâm góc θ rồi đặt trọng tâm tại C" thì Qi = C + Rot(θ) · (Pi − G), với G là trọng tâm của đa giác đầu vào (công thức dây giày). Phép đối xứng gương (lật) hoặc đổi kích thước không có dạng này và bị từ chối.
- **Cách checker kiểm tra:** với mỗi mảnh nộp, checker tìm phép xoay cộng phép dời khớp nhất từ đa giác đầu vào sang các đỉnh nộp (dùng trung bình các đỉnh và phép quay số phức), rồi yêu cầu mọi đỉnh nộp lệch bản khớp không quá ε = 0,000001 mm. Mọi kiểm tra tiếp theo (nằm trong vải, khe cắt) đều làm trên bản khớp, là một bản xoay chính xác của đa giác đầu vào. Vì vậy sai số làm tròn khi in số không bao giờ bị tính là biến dạng hình.
- **Hình tròn:** hình tròn bán kính r chỉ cần nộp tâm. Mảnh được đặt với tâm tại điểm đã nộp.
- **Nằm trong vải:** toàn bộ hình của mảnh nằm trong hình chữ nhật đóng [0, L] × [0, W]; chạm mép được phép.
- **Khe cắt:** khoảng cách Euclid nhỏ nhất giữa hai mảnh phải ≥ g = 1 mm, với mọi cặp mảnh, kể cả hai mảnh cùng một bộ. Hai mảnh giao nhau, chạm nhau hoặc nằm trong nhau có khoảng cách 0 nên vi phạm; khoảng cách đúng 1 mm vẫn hợp lệ.
- **Mảnh lõm:** một mảnh được phép nằm trong chỗ lõm của mảnh khác (ví dụ trong hõm của chữ L, chữ T hoặc hình sao lõm), miễn là khoảng cách giữa hai hình vẫn ≥ 1 mm.
- **Bộ:** các mảnh có cùng giá trị `set_id` thuộc cùng một bộ. Mỗi bộ phải có đủ mọi loại mảnh với đúng `quantity`. n là số giá trị `set_id` khác nhau.
- **Độ chính xác:** checker tính bằng số thực double (IEEE 754) và chấp nhận sai số ε = 0,000001 mm: khoảng cách giữa hai mảnh phải ≥ g − ε, mảnh phải nằm trong [−ε, L + ε] × [−ε, W + ε], và mỗi đỉnh nộp phải lệch bản khớp không quá ε. Thí sinh nên in tọa độ với ít nhất 9 chữ số thập phân và chừa biên an toàn lớn hơn ε. Checker không dùng ảnh.

## Giới hạn

- L = 6000 mm, W = 1500 mm
- Một bộ có tối đa 30 loại mảnh và tổng cộng tối đa 40 mảnh.
- Mỗi đa giác có 3–256 đỉnh.
- Thời gian chạy tối đa 2 phút cho mỗi bộ.

## Dữ liệu

Đầu vào là file JSON gồm L, W (mm) và danh sách loại mảnh. Khe g = 1 mm cố định cho mọi bộ test nên không ghi trong file. Mỗi loại mảnh có:

- `id`: tên loại mảnh.
- `quantity`: số lượng của loại mảnh này trong một bộ.
- `vertices`: các đỉnh đa giác `[x, y]` theo thứ tự ngược chiều kim đồng hồ (mm, số thực, tối đa 6 chữ số thập phân), hoặc `radius`: bán kính hình tròn (số nguyên không nhỏ hơn 1) thay cho `vertices`.

Đầu ra là danh sách các mảnh đã đặt. Mỗi mảnh gồm:

- `set_id`: số thứ tự của bộ (tương ứng với số lượng của bộ đó và là số nguyên).
- `piece_id`: tên loại mảnh.
- `vertices`: vị trí cuối cùng của từng đỉnh trên tấm vải, `[[x, y], ...]` (mm, số thực), cùng thứ tự với các đỉnh đầu vào. Chỉ dùng cho đa giác.
- `center`: `[x, y]`, vị trí cuối cùng của tâm (mm, số thực). Chỉ dùng cho hình tròn.

## Ví dụ định dạng

### Đầu vào

Tọa độ trong file là tọa độ riêng của từng mảnh, không cho biết mảnh sẽ nằm ở đâu trên tấm vải.

Ví dụ đầu vào (một bộ gồm 2 chữ nhật R1 và 1 hình tròn C1):

```json
{"L": 6000, "W": 1500, "pieces": [
  {"id": "R1", "quantity": 2, "vertices": [[0,0],[60,0],[60,80],[0,80]]},
  {"id": "C1", "quantity": 1, "radius": 50}
]}
```

### Đầu ra

Ví dụ đầu ra hợp lệ với n = 1: R1 thứ nhất giữ nguyên chỗ cũ. R1 thứ hai xoay 90° quanh trọng tâm (30, 40) rồi đặt trọng tâm tại (140, 30): đỉnh (0, 0) có vectơ (−30, −40) tính từ trọng tâm, xoay 90° thành (40, −30), cộng (140, 30) ra (180, 0); ba đỉnh còn lại cho (180, 60), (100, 60), (100, 0). Hình tròn có tâm tại (260, 50).

```json
{"placements": [
  {"set_id": 1, "piece_id": "R1", "vertices": [[0,0],[60,0],[60,80],[0,80]]},
  {"set_id": 1, "piece_id": "R1", "vertices": [[180,0],[180,60],[100,60],[100,0]]},
  {"set_id": 1, "piece_id": "C1", "center": [260, 50]}
]}
```

Với n = 2: toàn bộ mảnh set 2 dời qua phải 400 mm:

```json
{"placements": [
  {"set_id": 1, "piece_id": "R1", "vertices": [[0,0],[60,0],[60,80],[0,80]]},
  {"set_id": 1, "piece_id": "R1", "vertices": [[180,0],[180,60],[100,60],[100,0]]},
  {"set_id": 1, "piece_id": "C1", "center": [260, 50]},
  {"set_id": 2, "piece_id": "R1", "vertices": [[400,0],[460,0],[460,80],[400,80]]},
  {"set_id": 2, "piece_id": "R1", "vertices": [[580,0],[580,60],[500,60],[500,0]]},
  {"set_id": 2, "piece_id": "C1", "center": [660, 50]}
]}
```

## Cam kết về dữ liệu đầu vào

- Mọi đa giác là đa giác đơn, diện tích lớn hơn 0, không có lỗ, các đỉnh liệt kê ngược chiều kim đồng hồ.
- Hai đỉnh liên tiếp không trùng nhau; các đỉnh có thể thẳng hàng.
- Bán kính hình tròn là số nguyên không nhỏ hơn 1.
- L, W và bán kính đều là số nguyên (mm). Tọa độ đỉnh là số thực với tối đa 6 chữ số thập phân.
- Một loại mảnh là ảnh gương của loại khác thì là một loại riêng. Thí sinh không bao giờ phải lật mảnh.

## Sử dụng dữ liệu

- **Được phép:** chuyển file JSON đầu vào sang bất kỳ định dạng hoặc biểu diễn nội bộ nào (SVG, ảnh bitmap, lưới ô, đa giác xấp xỉ, thư viện hình học như Shapely) và dùng bất kỳ công thức hình học nào, tính từ các điểm đỉnh hoặc đo trên ảnh, để tìm lời giải.
- **Bắt buộc:** đầu ra là JSON các điểm đặt với tọa độ đỉnh sau cùng như ví dụ trên. Không nộp SVG hay ảnh.
- Kết quả chính thức chỉ do checker xác định, bằng hình học vector chính xác trên đỉnh và bán kính trong file JSON gốc. Checker không đọc SVG hay ảnh và không chấp nhận kết quả đo trên ảnh.
- **Lưu ý:** ảnh bitmap có sai số ở biên. Với độ phân giải 1 mm mỗi điểm ảnh, sai số có thể lớn hơn chính khe 1 mm, mà chỉ một vi phạm khe là lời giải bị tính n = 0. Nên kiểm tra lại bằng hình học vector trước khi nộp.
- **Lưu ý:** trục y của SVG hướng xuống còn trục y của đề hướng lên. Hình tròn xấp xỉ bằng đa giác sẽ lệch so với hình tròn thật mà checker dùng.
- **Không được phép:** nhận diện bộ test (theo tên file, mã băm, kích thước) để trả bố cục dựng sẵn, và truy cập mạng khi chạy. Lời giải phải tính bố cục từ dữ liệu đầu vào.

## Dữ liệu huấn luyện

Thư mục có 1000 file đầu vào, từ `set_000000.json` đến `set_000999.json`, theo đúng định dạng đầu vào ở trên. Các mảnh là đường viền rập quần thật (xem `README.md` trong thư mục). Trong các file này:

- Mỗi file có 6 đến 16 loại mảnh và 8 đến 40 mảnh mỗi bộ.
- Mỗi đa giác có 4 đến 96 đỉnh.
- Các file đầu vào khác dùng khác đường viền hoặc khác khoảng giá trị.

## Công bố và chấm điểm

Checker và công cụ vẽ SVG hiển thị cách đặt mảnh được công bố trên trang web của cuộc thi. Sẽ sử dụng bộ test để chấm điểm sau khi vào vòng chung kết.

- Mỗi bộ test được xếp hạng theo WA nhỏ nhất, tức n lớn nhất.
- Bộ test không hợp lệ hoặc vượt quá 2 phút có WA = L × W và vẫn cộng vào tổng.
- Hai tổng WA chênh nhau dưới 0,01 mm² được coi là bằng nhau và xếp theo thời gian chạy.

---

- **Link demo:** https://it-hackathon-2026.vercel.app/
- **Link dataset:** https://github.com/miqua2308/ITHackathon.git
