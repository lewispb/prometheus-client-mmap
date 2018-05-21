require 'prometheus/client/mmaped_dict'
require 'tempfile'

describe Prometheus::Client::MmapedDict do
  let(:tmp_file) { Tempfile.new('mmaped_dict') }
  let(:tmp_mmaped_file) { Prometheus::Client::Helper::MmapedFile.open(tmp_file.path) }

  after do
    tmp_mmaped_file.close
    tmp_file.close
    tmp_file.unlink
  end

  describe '#initialize' do
    describe "empty mmap'ed file" do
      it 'is initialized with correct size' do
        described_class.new(tmp_mmaped_file)

        expect(File.size(tmp_file.path)).to eq(tmp_mmaped_file.send(:initial_mmap_file_size))
      end
    end

    describe "mmap'ed file that is above minimum size" do
      let(:above_minimum_size) { Prometheus::Client::Helper::EntryParser::MINIMUM_SIZE + 1 }

      before do
        tmp_file.truncate(above_minimum_size)
      end

      it 'is initialized with the same size' do
        described_class.new(tmp_mmaped_file)

        tmp_file.open
        expect(tmp_file.size).to eq(above_minimum_size)
      end
    end
  end

  describe 'read on boundary conditions' do
    let(:locked_file) { Prometheus::Client::Helper::MmapedFile.ensure_exclusive_file }
    let(:mmaped_file) { Prometheus::Client::Helper::MmapedFile.open(locked_file) }
    let(:target_size) { 4096 }
    let(:iterations) { 4096 / 32 }
    let(:dummy_key) { '1234' }
    let(:dummy_value) { 1.0 }
    let(:expected) { { dummy_key => dummy_value } }

    before do
      Prometheus::Client.configuration.multiprocess_files_dir = Dir.tmpdir

      data = described_class.new(Prometheus::Client::Helper::MmapedFile.open(locked_file))

      # This test exercises the case when the value ends on the last byte.
      # To generate a file like this, we create entries that require 32 bits
      # total to store with a 7-bits padding at the end.
      #
      # Since there is a 1-byte header, add an entry that will occupy the
      # next 3 bytes to start on an even boundary.
      data.write_value(dummy_key, dummy_value)

      (1..iterations - 1).each do |i|
        text = (1000000000000 + i).to_s
        expected[text] = i.to_f
        data.write_value(text, i)
      end

      data.close
    end

    it 'reads all the values' do
      values = described_class.read_all_values(locked_file)

      expect(values.count).to eq(iterations)
      expect(values).to match_array(expected.to_a)
    end
  end

  describe 'read and write values' do
    let(:locked_file) { Prometheus::Client::Helper::MmapedFile.ensure_exclusive_file }
    let(:mmaped_file) { Prometheus::Client::Helper::MmapedFile.open(locked_file) }

    before do
      Prometheus::Client.configuration.multiprocess_files_dir = Dir.tmpdir

      data = described_class.new(Prometheus::Client::Helper::MmapedFile.open(locked_file))
      data.write_value('foo', 100)
      data.write_value('bar', 500)

      data.close
    end

    after do
      mmaped_file.close if File.exist?(mmaped_file.filepath)
      Prometheus::Client::Helper::FileLocker.unlock(locked_file) if File.exist?(mmaped_file.filepath)
      File.unlink(locked_file) if File.exist?(mmaped_file.filepath)
    end

    it '#read_all_values' do
      values = described_class.read_all_values(locked_file)

      expect(values.count).to eq(2)
      expect(values[0]).to eq(['foo', 100])
      expect(values[1]).to eq(['bar', 500])
    end

    it '#read_all_positions' do
      data = described_class.new(Prometheus::Client::Helper::MmapedFile.open(locked_file))

      positions = data.positions

      # Generated via https://github.com/luismartingarcia/protocol:
      # protocol "Used:4,Pad:4,K1 Size:4,K1 Name:4,K1 Value:8,K2 Size:4,K2 Name:4,K2 Value:8"
      #
      # 0                   1                   2                   3
      # 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
      # +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
      # |  Used |  Pad  |K1 Size|K1 Name|   K1 Value    |K2 Size|K2 Name|
      # +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
      # |  K2 Value   |
      # +-+-+-+-+-+-+-+
      expect(positions).to eq({ 'foo' => 16, 'bar' => 32 })
    end

    describe '#write_value' do
      it 'writes values' do
        # Reload dictionary
        #
        data = described_class.new(mmaped_file)
        data.write_value('new value', 500)
        # Overwrite existing values
        data.write_value('foo', 200)
        data.write_value('bar', 300)

        values = described_class.read_all_values(locked_file)

        expect(values.count).to eq(3)

        expect(values[0]).to eq(['foo', 200])
        expect(values[1]).to eq(['bar', 300])
        expect(values[2]).to eq(['new value', 500])
      end

      context 'when mmaped_file got deleted' do
        it 'is able to write to and expand metrics file' do
          data = described_class.new(mmaped_file)
          data.write_value('new value', 500)
          FileUtils.rm(mmaped_file.filepath)

          1000.times do |i|
            data.write_value("new new value #{i}", 567)
          end

          expect(File.exist?(locked_file)).not_to be_truthy
        end
      end
    end
  end
end
