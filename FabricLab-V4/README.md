# Fabric Lab V4 · Cụm lặp

Bản chạy độc lập. Mở **index.html** trên Chrome hoặc Edge, chọn bộ test hoặc **Thêm bộ test**. Khi mở trang hoặc đổi dữ liệu, ứng dụng tự chạy chế độ đang chọn. Nút **So sánh V3+ và V4** bắt đầu lại hai lượt tuần tự với cùng dữ liệu và seed 1. Chọn 5 giây cho mỗi lượt thì tổng thời gian chờ khoảng 10 giây. Mỗi lượt có tối đa 110 giây.

Bảng so sánh ghi số bộ, tỷ lệ dùng vải, thời điểm đầu tiên đạt số bộ cuối và nhánh tạo ra nghiệm. Sau khi chạy xong, màn hình hiển thị bố cục V4. Chọn mốc **V4 · Cụm lặp** rồi nhấn **Xem cụm rập**. Mảnh cùng màu có đường nối tâm, cụm ba có hai đường nối. Mốc khác có thể do V3+ hay một nhánh lấp hốc tạo ra.

## Đo hiệu năng bằng Node.js

Chạy trong thư mục FabricLab-V4. Không cần cài thêm gói. Đã thử Node 24.

```powershell
node compare.cjs 5 1
node compare.cjs 15 1 samples/set_000009.json ket-qua-009
node compare.cjs 110 1 samples ket-qua-110s
```

Thứ tự tham số là số giây mỗi lượt, seed, file JSON hoặc thư mục đầu vào, thư mục đầu ra **mới**. Bỏ tham số cuối để chỉ in ra terminal. Trên 5 test, ngân sách 110 giây mỗi thuật toán có thể mất hơn 18 phút. Mỗi bộ được chạy lần lượt và đảo thứ tự hai chế độ giữa các test. Thư mục kết quả chứa JSON của cả hai chế độ và report.jsonl. Lặp lại với seed khác và thư mục mới để đo độ ổn định.

- **n** là số bộ hợp lệ, **wa** là diện tích thừa theo mm², **utilization** là tỷ lệ vải sử dụng trong khoảng 0–1.
- **wall** đo giây từ khi gọi worker đến khi nhận kết quả, chưa gồm lần kiểm tra độc lập sau chạy. **found** đo giây bên trong solver đến mốc có số bộ cuối cùng. Có thể đạt mốc sớm rồi tiếp tục tìm đến hết thời gian.
- **mode** là chế độ người dùng chọn. **method** là nhánh thực sự tạo ra nghiệm cuối. **watchdog** cho biết worker có bị dừng ngoài vòng tìm kiếm hay không.
- Các bộ đếm v4 là tổng trên tất cả lượt thử, kể cả các bố cục bị loại. Không dùng bộ đếm để suy ra số cụm trong bố cục cuối.

Để chạy riêng và kiểm tra JSON, dùng tên file đầu ra chưa tồn tại.

```powershell
node cli.cjs solve samples/set_000009.json output-v4.json 10 v4 1
node cli.cjs check samples/set_000009.json output-v4.json
node tests/check.cjs
node tests/v4.cjs
```

## Thuật toán đã hiện thực

Lõi mới trong [src/v4.js](src/v4.js), điều phối trong [src/engine.js](src/engine.js). Khi chỉnh sửa nguồn, chạy `node build.cjs` và tải lại trang. Chế độ v3plus dùng lại lõi xếp chéo của V3. Chế độ v4 xen kẽ tìm kiếm mới với các chiến thuật V3+, dùng chung kiểm tra hình học cuối. Đây là phép so sánh hai chế độ hoàn chỉnh.

1. **Shape Matching** dùng lát cắt 2 mm. Thử góc vuông, góc căn theo cạnh dài nhất, ±2°, ±3°, ±6°, ±9° quanh hướng vuông. Ghép hai đường biên ở nhiều độ lệch dọc rồi lọc theo mật độ và nhóm chiều cao.
2. **Mixed Clustering** tạo AA, AB, BA, ABA và BAB trong danh sách loại chính. Tối đa ba đối tác mỗi loại. Mỗi lần đặt đều kiểm tra số lượng còn lại. Mảnh đơn vẫn có thể thắng khi cụm không vừa.
3. **Periodic Packing** tính bước dịch ngang từ độ rộng lớn nhất trên cùng một lát của cụm cộng 1,001 mm. Thử các vị trí gần biên vải và chỗ đường biên thay đổi. Chọn theo mức tăng diện tích đường bao, mép phải và số mảnh đặt được. Mỗi lượt đặt tối đa 2, 3, 5 hoặc 8 bản theo cấu hình.
4. **Global Compaction** tạo ràng buộc giữa các khoảng chiếm chỗ liền kề của mọi mảnh đã đặt, giữ thứ tự và dồn trái tối đa sáu lượt. Sau đó dùng hàm fill của V3 để chèn phần thiếu. Mọi nghiệm phải qua geometry.js trước khi được lưu.
5. Lượt V4 đầu thử đạt 77% cận số bộ theo diện tích, tối thiểu tăng một bộ nếu còn dư địa. Nếu thất bại vẫn giữ nghiệm đã kiểm tra. Tối đa 12 cấu hình V4 khác nhau cho một mục tiêu, sau đó các nhánh cũ tiếp tục tìm kiếm.

## Giới hạn

Đây là V4 hình học đầu tiên. Cụm tối đa ba mảnh, chu kỳ nằm ngang và nén theo trục X. Chưa có lưới lặp xiên hai chiều, tối ưu dịch chuyển tự do theo cả hai trục hoặc mô hình AI đã train. Kiểm tra nội bộ không thay thế checker của ban tổ chức. Không bảo đảm V4 luôn thắng V3+ trên dữ liệu mới.
