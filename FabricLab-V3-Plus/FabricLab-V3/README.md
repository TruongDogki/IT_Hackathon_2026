# Fabric Lab V3+ · Xếp chéo

Mở index.html để chạy chế độ V3+ mặc định, hoặc chọn V3 để đối chiếu bản cũ. Trong thư mục này, chạy `node cli.cjs solve samples/set_000009.json plus.json 10 v3plus` để chọn V3+ bằng CLI. CLI vẫn mặc định v3 khi bỏ tên chế độ. Benchmark bên dưới đo V2 và V3 cũ.

Các lượt xếp chéo thử thêm ±3°, ±6°, ±9° cho cặp chính, thử thứ tự theo diện tích tăng dần, dành các dải dài có tỷ lệ cạnh từ 8:1 cho lượt chèn riêng. Một số lượt thử đổi đối tác giữa hai cặp nếu tổng hộp bao nhỏ hơn. Đây là một tiêu chí cục bộ, có thể bỏ lỡ các cặp tốt khi xếp cả tấm.

Kết quả result-000009-plus.json lấy từ Chrome trong phiên 10 giây, đạt 26 bộ, 442 mảnh, 81,70%. Có 104 mảnh nghiêng và 52 cặp cùng loại. Tệp đã qua kiểm tra nội bộ. Chưa có kết luận cho toàn bộ test hay tối ưu toàn cục.

# Fabric Lab V3 · Xếp rập trên vải

**Mở index.html bằng Chrome hoặc Edge.** Ứng dụng chạy ngay trong trình duyệt, không cần cài thư viện, máy chủ hay kết nối mạng. Có thể gửi riêng index.html. Trong file ZIP có thêm mã nguồn, công cụ dòng lệnh, 5 đầu vào và một kết quả để đối chiếu.

## Trình bày trong 3 phút

1. Giữ mẫu set_000009 và V3. Chờ hết 10 giây. Mỗi bộ cần 17 mảnh của 10 loại. Khổ vải rộng 1.500 mm, dài 6.000 mm. Tính theo diện tích thì tối đa 31 bộ. Khe 1 mm và hình dạng có thể khiến mức này bất khả thi.
2. Bấm **Xếp theo hàng**, rồi **Xem từng bước**. Màu xám biểu diễn hộp bao. Giải thích vì sao một mảnh nhỏ có thể vừa hốc nhưng bị hộp bao chặn. Đóng chế độ từng bước.
3. Chọn **Tốt nhất** hoặc một mốc **V3 · Beam + chèn** trong lịch sử. Nếu mốc giữ nguyên một số cặp thì có nút **Xem cặp rập**. Hai mảnh cùng màu được nối bằng một đoạn thẳng là một cặp. Các đường nối chỉ để minh họa.
4. Bấm **Xem từng bước**, kéo thanh trượt. Mảnh cam là mảnh đang xem. Tại bước chèn, chọn góc khả thi khác để thấy hình tím. Đó là lựa chọn từng được xét lúc đặt, không nhất thiết còn khả thi sau khi sửa vùng. Chế độ này phát lại các mảnh còn trong nghiệm.
5. Mở **Cách hoạt động**, xem số nhánh, các mảnh còn thiếu và bộ đếm sửa vùng. Bộ đếm tính cả các nhánh không được giữ. Số lần đi lùi bằng 0 nghĩa là phiên đó không chấp nhận bước xấu hơn.
6. Bấm **Tải kết quả** để xuất toàn bộ mốc đang chọn. Nếu cần đối chiếu kết quả mẫu, chọn set_000009 rồi bấm **Kiểm tra kết quả** và mở result-000009.json. Tệp này có 25 bộ, 425 mảnh và tỷ lệ sử dụng 78,56%. Tệp lưu tọa độ cuối nên không có lịch sử ghép cặp. Solver không đọc tệp này khi tìm nghiệm.
7. Đổi sang **V2 · ALNS**, giữ cùng ngân sách rồi bấm **Chạy lại**. Ghi kết quả trước khi đổi vì lịch sử chỉ giữ phiên đang xem. Có thể dùng **Thêm bộ test** để nhập nhiều JSON. Thời gian và số bộ có thể thay đổi theo máy.

## Thiết kế thực tế

- Bộ giải luôn lưu nghiệm xếp hàng đã kiểm tra. Mỗi lượt nhắm thêm một bộ. V3 luân phiên dựng đường viền, lấp hốc V2 và tìm kiếm bằng cụm để không phụ thuộc duy nhất một cách đặt.
- src/search.js phân nhóm theo diện tích và chiều dài, tạo cặp cùng hoặc khác loại, thử các độ lệch và giữ tối đa sáu cấu hình mỗi cặp loại. Beam Search giữ tối đa bốn nhánh ở các bước trọng yếu. Chi phí xét độ dài, khoảng trống, độ gồ ghề và mức áp sát. Khi sửa, từng mảnh có thể tách khỏi cụm.
- Chỉ mục theo dải ngang 2 mm lưu nhiều đoạn tách rời. Dò khoảng trống theo từng lát, lưu vị trí bắt đầu đã biết khi chèn thêm bản sao. Khi còn ít mảnh, dùng ước lượng regret từ các vị trí khác nhau để ưu tiên mảnh ít lựa chọn.
- ALNS chọn tháo mảnh sát mép, cụm gần nhau, mảnh nhỏ hoặc vật cản ước lượng theo hộp. UCB1 cập nhật mức ưu tiên theo tiến triển trong từng test. Simulated Annealing cho phép tăng tạm thời phần thiếu. Giữ tối đa ba trạng thái dở cùng mục tiêu để thử lại, nén cục bộ một số mảnh ở mép phải và thử thêm góc ±2°, ±0,5°, ±0,1°.
- src/geometry.js kiểm tra tọa độ gốc sau phép quay và dời, biên, khe, chứa nhau và số lượng. Kết quả cuối vẫn cần qua checker BTC.

V3 dùng heuristic, chưa chứng minh tối ưu toàn cục. Dải có thể bỏ qua khe nhỏ. Ghép cụm và nén có giới hạn, không giải bài toán nén liên tục toàn cục. UCB1 là cơ chế học trực tuyến trong từng test. Không có mô hình neural huấn luyện sẵn. Lõi giới hạn 10.000 mảnh đã đặt. Đầu vào cần tuân thủ quy ước hình học của cuộc thi.

## Dòng lệnh

Mở terminal **trong thư mục FabricLab-V3**. Đã thử với Node.js 24.15.0, không cần npm install.

```powershell
node cli.cjs solve samples/set_000009.json output.json 10 v3 1
node cli.cjs check samples/set_000009.json output.json
node cli.cjs batch samples results 5 v3
node benchmark.cjs 5
node tests/check.cjs
```

Tham số sau đường dẫn đầu ra lần lượt là số giây tìm kiếm (tối đa 110), chế độ v3, hybrid (V2) hoặc contour, và seed nguyên dương. CLI yêu cầu tên đầu ra mới. Dùng dấu - để đọc stdin hoặc ghi stdout. Log đi qua stderr. Batch ghi report.jsonl cùng các tệp kết quả. Benchmark chạy hybrid và v3 tuần tự trên năm mẫu và kiểm tra lại tọa độ đã xuất.

CLI giữ bản JSON đã xác nhận ở tiến trình chính. Hạn dừng worker có dự phòng, thời gian khởi tạo và ghi file có thể khiến tổng thời gian khác ngân sách tìm kiếm. Cần đo trên máy chấm trước khi chọn cấu hình thi. Chạy `node build.cjs` để tạo lại index.html sau khi thay đổi src hoặc samples. Mọi tệp cần thiết đều nằm trong gói này.


## Đối chiếu khi demo

Một lượt thử cùng ngân sách tìm kiếm 5 giây trên máy phát triển, với đầy đủ số đo trong benchmark.jsonl. Tất cả đầu ra được kiểm tra lại bằng bộ kiểm tra nội bộ.

| Mẫu | V2 hybrid | V3 |
|---|---:|---:|
| 000009 | 24 | 24 |
| 000003 | 15 | 15 |
| 000000 | 27 | 26 |
| 000015 | 9 | 9 |
| 000042 | 33 | 33 |

Mốc 25 bộ trong result-000009.json là lượt riêng 10 giây. Chưa thể kết luận V3 nhanh hoặc tốt hơn V2 trên toàn bộ dữ liệu. Chạy lại theo cùng ngân sách và theo dõi tổng WA khi chọn chiến thuật cho cuộc thi.

