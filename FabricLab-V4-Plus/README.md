# Fabric Lab V4+ · Ghép cụm và thu hồi

Mở **index.html** bằng Chrome hoặc Edge. Chạy trực tiếp trên máy, không cần server, trình biên dịch C++ hay model AI. Đây là bản JavaScript độc lập, triển khai cơ chế HFPR trên cấu trúc hình học V4. Bản V4 gốc, FabricLab-HFPR và nguồn C++ trong product vẫn nằm riêng.

## Thử trên giao diện

1. Chọn **set_000003** hoặc **Thêm bộ test** để đọc JSON riêng. Trang tự chạy khi đổi mẫu.
2. Chọn 5 giây và bấm **So sánh V4 và V4+**. Hai lượt chạy tuần tự với seed 1. Tổng thời gian bằng khoảng hai lần ngân sách đã chọn.
3. Chuyển giữa **Xem bố cục V4** và **Xem bố cục V4+**. Chọn mốc, xem cụm và phát lại từng mảnh. Nút **Tải kết quả** lưu mốc đang xem. **Kiểm tra kết quả** dùng để nạp JSON trên cùng đầu vào.
4. Theo dõi số lượt hạ mục tiêu, mảnh thu hồi, cụm tách, cặp ghép lại và số lần thử thêm bộ phía dưới. Các bộ đếm gồm cả nhánh bị loại. Phát lại theo thứ tự của nghiệm đã lưu, không phải lịch sử mọi thao tác tháo và chèn.

## V4+ ghép hai thuật toán ở đâu?

- [src/v4.js](src/v4.js) dựng cụm hỗn hợp 2–3 mảnh, tính bước lặp ngang, chọn vị trí và dồn trái. V4+ truy cập trực tiếp bố cục dở dang qua frame(). Khi ghép, phép tính độ rộng lớn nhất theo lát giúp loại ứng viên kém trước khi cấp phát mảng đường bao.
- [src/plus.js](src/plus.js) dùng bố cục đó để cân bằng số lượng theo HFPR. Mục tiêu đầu khoảng 84% cận diện tích, luôn thử cao hơn nghiệm hiện có. Xếp tiếp các loại còn thiếu theo diện tích nhân số lượng. Nếu mắc kẹt, giảm mục tiêu, lấy ra các bản sao dư ngoài cùng bên phải và thử lại trên chính lưới hiện tại. Nhánh này dừng hạ tại khoảng 72% cận hoặc một bộ trên nghiệm tốt nhất, tùy giá trị nào cao hơn. Các nhánh khác vẫn tìm mục tiêu thấp hơn khi cần.
- Ví dụ một bộ cần 1 A và 2 B. Nếu đã đặt 6 A nhưng chỉ còn chỗ cho 10 B, có thể hạ mục tiêu từ 6 xuống 5, thu hồi một A ngoài cùng, giữ 5 A và 10 B. Các thành viên còn lại của cụm bị tách vẫn giữ nguyên vị trí. Mỗi lần thu hồi phải cập nhật các lát liên quan và xóa bộ nhớ vị trí bị chắn.
- Nếu lượt đầu còn dưới 79% cận số bộ, thử ưu tiên các mảnh có cạnh hộp bao dài nhất. Các vòng sau thay đổi thứ tự, độ dài chu kỳ và cách sửa vùng. Các ngưỡng này là tham số thử nghiệm, không phải giới hạn toán học.
- Khi tìm bộ tiếp theo, V4+ giữ tối đa ba bố cục gần hoàn chỉnh, chọn vùng sát mép, tháo cả cụm liên quan rồi thử ghép cặp khác loại bằng mẫu hình đã lưu. Nếu không đạt, nghiệm cũ vẫn còn. Mã bộ được gán lại theo số lượng từng loại sau thu hồi.
- [src/engine.js](src/engine.js) điều phối các nhánh theo thời gian. Mốc **Cân bằng theo loại** và **Tái ghép** đến từ phần kết hợp. Mốc **Cụm lặp**, **Xếp chéo** và các nhánh khác cho biết chiến thuật gốc đã tìm được nghiệm. [src/geometry.js](src/geometry.js) kiểm tra tọa độ, số lượng, phép xoay, biên vải và khoảng cách 1 mm trước khi lưu.
- V4+ dùng quy tắc cố định cho các thao tác sửa vùng. Không dùng AI, không cần train. Chế độ V4 làm đối chứng vẫn giữ cơ chế chọn nhánh cũ.

## Benchmark và kiểm thử

Trong [lượt đo đã lưu](results/benchmark.csv), 5 giây mỗi chế độ, seed 1, V4+ hơn một bộ ở set_000001, set_000003 và set_000004, hòa 7 mẫu còn lại. Trung bình sử dụng vải từ 78,27% lên 79,68%. Thời điểm đạt số bộ cuối trung bình từ 2,79 xuống 1,71 giây. Cả hai vẫn chạy khoảng 5 giây mỗi test. Một lượt V4 trước đó trên set_000001 và set_000004 đã đạt tương ứng 23 và 14 bộ, bằng V4+ lần này. Kết quả phụ thuộc vào tốc độ máy và thời điểm dừng. Trên set_000003, nhánh cân bằng V4+ đạt 16 bộ, V4 đạt 15 bộ. Trên set_000009 cả hai cùng đạt 26 bộ bằng nhánh xếp chéo.

Chạy từ thư mục FabricLab-V4-Plus bằng Node.js. Không cần npm install.

```powershell
node tests/check.cjs
node tests/v4.cjs
node tests/plus.cjs
node compare.cjs 5 1
node compare.cjs 30 1 samples/set_000003.json run-003
node compare.cjs 110 1 samples run-110
node cli.cjs solve samples/set_000009.json output-plus.json 10 v4plus 1
node cli.cjs check samples/set_000009.json output-plus.json
```

compare.cjs nhận lần lượt số giây mỗi chế độ, seed, file hoặc thư mục test, thư mục đầu ra mới. Nếu bỏ đầu ra, chương trình chỉ in kết quả. Đổi tên thư mục để chạy lần khác. Sau khi sửa mã nguồn, dùng `node build.cjs` để tạo lại index.html.

Hai thư mục results/demo và results/extra lưu JSON hai chế độ và report.jsonl. Nhóm extra dùng set_000001, 000002, 000004, 000005, 000006 từ product/IT_Hackathon_2026/data/train. Trường found là thời gian nội bộ đến lần đầu đạt số bộ cuối cùng, wall là thời gian chờ worker. Thời gian tìm kiếm tổng thể vẫn có thể dùng hết ngân sách. Thứ tự hai chế độ đảo giữa các test trong CLI. Kết quả trên một seed không bảo đảm cải thiện trên mọi test. Checker chính thức của BTC quyết định tính hợp lệ khi nộp thi.
