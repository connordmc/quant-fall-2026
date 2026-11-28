// Cycle counter for the quote engine (fpga/PLAN.md section 4).
//
// Sits on the engine's input and output AXI-Stream links as pure wires (adds 0 cycles), timestamps every
// input handshake with a free-running 64-bit counter, and on the matching output handshake records
// latency = now - t_in for BOOK packets (type byte tdata[7:0] == 0). Packets leave the engine in order,
// one out per one in, so a small FIFO of input timestamps pairs them up.
//
// AXI4-Lite registers (32-bit, byte offsets):
//   0x00 CTRL      RW  bit0 = clear statistics (write 1; self-clearing), bit1 = enable measuring
//   0x04 CNT_LO    R   counter[31:0]; reading it latches counter[63:32] into CNT_HI
//   0x08 CNT_HI    R   latched counter[63:32]
//   0x0C LAST_LAT  R   cycles, last BOOK packet
//   0x10 LAST_SEQ  R   seq of that packet (tdata[31:8], 24 bits)
//   0x14 COUNT     R   BOOK packets measured
//   0x18 MIN       R   cycles (0xFFFFFFFF until the first packet)
//   0x1C MAX       R   cycles
//   0x20 SUM_LO    R   sum of latencies [31:0]
//   0x24 SUM_HI    R   [63:32]
//   0x28 CLK_KHZ   R   build-time constant: the clock this runs on, in kHz
//   0x80+4i HIST[i] R  i = 0..31: packets with latency i cycles; HIST[32] (0x100): 32 cycles or more
`timescale 1ns / 1ps
`default_nettype none

module latency_probe #(
    parameter integer IN_W    = 256,       // engine input packet width (bits)
    parameter integer OUT_W   = 128,       // engine output packet width (bits)
    parameter integer CLK_KHZ = 300000,
    parameter integer FIFO_LG = 4          // timestamp FIFO depth = 2^FIFO_LG packets in flight
) (
    input  wire                 aclk,
    input  wire                 aresetn,
    // engine input link: s_in from the source, m_in to the engine
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 s_in TDATA" *)  input  wire [IN_W-1:0]   s_in_tdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 s_in TKEEP" *)  input  wire [IN_W/8-1:0] s_in_tkeep,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 s_in TSTRB" *)  input  wire [IN_W/8-1:0] s_in_tstrb,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 s_in TLAST" *)  input  wire              s_in_tlast,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 s_in TVALID" *) input  wire              s_in_tvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 s_in TREADY" *) output wire              s_in_tready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_in TDATA" *)  output wire [IN_W-1:0]   m_in_tdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_in TKEEP" *)  output wire [IN_W/8-1:0] m_in_tkeep,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_in TSTRB" *)  output wire [IN_W/8-1:0] m_in_tstrb,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_in TLAST" *)  output wire              m_in_tlast,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_in TVALID" *) output wire              m_in_tvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_in TREADY" *) input  wire              m_in_tready,
    // engine output link: s_out from the engine, m_out to the sink
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 s_out TDATA" *)  input  wire [OUT_W-1:0]   s_out_tdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 s_out TKEEP" *)  input  wire [OUT_W/8-1:0] s_out_tkeep,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 s_out TSTRB" *)  input  wire [OUT_W/8-1:0] s_out_tstrb,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 s_out TLAST" *)  input  wire               s_out_tlast,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 s_out TVALID" *) input  wire               s_out_tvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 s_out TREADY" *) output wire               s_out_tready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_out TDATA" *)  output wire [OUT_W-1:0]   m_out_tdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_out TKEEP" *)  output wire [OUT_W/8-1:0] m_out_tkeep,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_out TSTRB" *)  output wire [OUT_W/8-1:0] m_out_tstrb,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_out TLAST" *)  output wire               m_out_tlast,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_out TVALID" *) output wire               m_out_tvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 m_out TREADY" *) input  wire               m_out_tready,
    // AXI4-Lite slave
    input  wire [11:0] s_axi_awaddr,
    input  wire        s_axi_awvalid,
    output reg         s_axi_awready,
    input  wire [31:0] s_axi_wdata,
    input  wire [3:0]  s_axi_wstrb,
    input  wire        s_axi_wvalid,
    output reg         s_axi_wready,
    output wire [1:0]  s_axi_bresp,
    output reg         s_axi_bvalid,
    input  wire        s_axi_bready,
    input  wire [11:0] s_axi_araddr,
    input  wire        s_axi_arvalid,
    output reg         s_axi_arready,
    output reg  [31:0] s_axi_rdata,
    output wire [1:0]  s_axi_rresp,
    output reg         s_axi_rvalid,
    input  wire        s_axi_rready
);
    // ---------------------------------------------------------------- passthrough (0 cycles)
    assign m_in_tdata   = s_in_tdata;
    assign m_in_tkeep   = s_in_tkeep;
    assign m_in_tstrb   = s_in_tstrb;
    assign m_in_tlast   = s_in_tlast;
    assign m_in_tvalid  = s_in_tvalid;
    assign s_in_tready  = m_in_tready;
    assign m_out_tdata  = s_out_tdata;
    assign m_out_tkeep  = s_out_tkeep;
    assign m_out_tstrb  = s_out_tstrb;
    assign m_out_tlast  = s_out_tlast;
    assign m_out_tvalid = s_out_tvalid;
    assign s_out_tready = m_out_tready;

    wire in_fire  = s_in_tvalid & m_in_tready;
    wire out_fire = s_out_tvalid & m_out_tready;

    // ---------------------------------------------------------------- free-running counter
    reg [63:0] counter;
    always @(posedge aclk) begin
        if (!aresetn) counter <= 64'd0;
        else          counter <= counter + 64'd1;
    end

    // ---------------------------------------------------------------- input timestamps, in order
    localparam integer DEPTH = 1 << FIFO_LG;
    reg [63:0]        ts_mem   [0:DEPTH-1];
    reg [23:0]        seq_mem  [0:DEPTH-1];
    reg               book_mem [0:DEPTH-1];
    reg [FIFO_LG:0]   wr_ptr, rd_ptr;              // one extra bit tells full from empty
    wire              fifo_empty = (wr_ptr == rd_ptr);

    always @(posedge aclk) begin
        if (in_fire) begin
            ts_mem[wr_ptr[FIFO_LG-1:0]]   <= counter;
            seq_mem[wr_ptr[FIFO_LG-1:0]]  <= s_in_tdata[31:8];
            book_mem[wr_ptr[FIFO_LG-1:0]] <= (s_in_tdata[7:0] == 8'd0);
        end
    end
    always @(posedge aclk) begin
        if (!aresetn) begin
            wr_ptr <= 0;
            rd_ptr <= 0;
        end else begin
            if (in_fire) wr_ptr <= wr_ptr + 1'b1;
            if (out_fire && !fifo_empty) rd_ptr <= rd_ptr + 1'b1;
        end
    end

    // head of the FIFO = the packet now leaving the engine
    wire [63:0] head_ts   = ts_mem[rd_ptr[FIFO_LG-1:0]];
    wire [23:0] head_seq  = seq_mem[rd_ptr[FIFO_LG-1:0]];
    wire        head_book = book_mem[rd_ptr[FIFO_LG-1:0]];
    wire [63:0] lat64     = counter - head_ts;
    wire [31:0] lat       = (lat64[63:32] != 32'd0) ? 32'hFFFFFFFF : lat64[31:0];
    wire        measure   = out_fire && !fifo_empty && head_book;

    // ---------------------------------------------------------------- statistics
    reg        enable;
    reg        clear_pulse;
    reg [31:0] last_lat, count, min_lat, max_lat;
    reg [23:0] last_seq;
    reg [63:0] sum_lat;
    reg [31:0] hist [0:32];
    wire [5:0] bin = (lat >= 32'd32) ? 6'd32 : {1'b0, lat[4:0]};
    integer i;

    always @(posedge aclk) begin
        if (!aresetn || clear_pulse) begin
            last_lat <= 0;
            last_seq <= 0;
            count    <= 0;
            min_lat  <= 32'hFFFFFFFF;
            max_lat  <= 0;
            sum_lat  <= 0;
            for (i = 0; i <= 32; i = i + 1) hist[i] <= 0;
        end else if (measure && enable) begin
            last_lat <= lat;
            last_seq <= head_seq;
            count    <= count + 1'b1;
            if (lat < min_lat) min_lat <= lat;
            if (lat > max_lat) max_lat <= lat;
            sum_lat  <= sum_lat + {32'd0, lat};
            hist[bin] <= hist[bin] + 1'b1;
        end
    end

    // ---------------------------------------------------------------- AXI4-Lite
    assign s_axi_bresp = 2'b00;
    assign s_axi_rresp = 2'b00;
    reg [31:0] cnt_hi_latch;

    // write: accept address and data together, one transaction at a time
    always @(posedge aclk) begin
        if (!aresetn) begin
            s_axi_awready <= 1'b0;
            s_axi_wready  <= 1'b0;
            s_axi_bvalid  <= 1'b0;
            enable        <= 1'b1;
            clear_pulse   <= 1'b0;
        end else begin
            clear_pulse <= 1'b0;
            if (s_axi_awvalid && s_axi_wvalid && !s_axi_awready && !s_axi_bvalid) begin
                s_axi_awready <= 1'b1;
                s_axi_wready  <= 1'b1;
                if (s_axi_awaddr[11:2] == 10'd0 && s_axi_wstrb[0]) begin
                    enable      <= s_axi_wdata[1];
                    clear_pulse <= s_axi_wdata[0];
                end
            end else begin
                s_axi_awready <= 1'b0;
                s_axi_wready  <= 1'b0;
            end
            if (s_axi_awready) s_axi_bvalid <= 1'b1;
            else if (s_axi_bvalid && s_axi_bready) s_axi_bvalid <= 1'b0;
        end
    end

    // read
    wire [9:0] ra = s_axi_araddr[11:2];
    wire [9:0] hidx = ra - 10'd32;                 // HIST[i] at word 32 + i
    always @(posedge aclk) begin
        if (!aresetn) begin
            s_axi_arready <= 1'b0;
            s_axi_rvalid  <= 1'b0;
            s_axi_rdata   <= 32'd0;
            cnt_hi_latch  <= 32'd0;
        end else begin
            if (s_axi_arvalid && !s_axi_arready && !s_axi_rvalid) begin
                s_axi_arready <= 1'b1;
                s_axi_rvalid  <= 1'b1;
                case (ra)
                    10'd0:  s_axi_rdata <= {30'd0, enable, 1'b0};
                    10'd1:  begin s_axi_rdata <= counter[31:0]; cnt_hi_latch <= counter[63:32]; end
                    10'd2:  s_axi_rdata <= cnt_hi_latch;
                    10'd3:  s_axi_rdata <= last_lat;
                    10'd4:  s_axi_rdata <= {8'd0, last_seq};
                    10'd5:  s_axi_rdata <= count;
                    10'd6:  s_axi_rdata <= min_lat;
                    10'd7:  s_axi_rdata <= max_lat;
                    10'd8:  s_axi_rdata <= sum_lat[31:0];
                    10'd9:  s_axi_rdata <= sum_lat[63:32];
                    10'd10: s_axi_rdata <= CLK_KHZ;
                    default: s_axi_rdata <= (ra >= 10'd32 && ra <= 10'd64) ? hist[hidx[5:0]] : 32'd0;
                endcase
            end else begin
                s_axi_arready <= 1'b0;
                if (s_axi_rvalid && s_axi_rready) s_axi_rvalid <= 1'b0;
            end
        end
    end
endmodule

`default_nettype wire
