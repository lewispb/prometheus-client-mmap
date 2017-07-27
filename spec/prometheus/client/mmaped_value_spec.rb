require 'prometheus/client/mmaped_dict'
require 'tempfile'

describe Prometheus::Client::MmapedValue do
  let(:temp_dir) { Dir.mktmpdir('mmaped_value_text') }

  after(:all) do
    begin
      # closing and unmapping files to allow them to be deleted
      ObjectSpace.each_object(Prometheus::Client::MmapedDict, &:close)
      FileUtils.rm_rf(temp_dir)
    rescue StandardError => ex
      puts "Files cleanup caused #{ex}"
    end
  end

  before do
    allow(Prometheus::Client.configuration).to receive(:multiprocess_files_dir).and_return(temp_dir)
  end

  describe '#initialize' do
    let(:pid) { 1234 }
    before do
      described_class.class_variable_set(:@@files, {})
      described_class.class_variable_set(:@@pid, pid)
      allow(Process).to receive(:pid).and_return(pid)
    end

    describe 'counter type object initialized' do
      let!(:counter) { described_class.new(:counter, :counter, 'counter', {}) }

      describe 'PID unchanged' do
        it 'initializing gauge MmapValue object type keeps old file data' do
          described_class.new(:gauge, :gauge, 'gauge', {}, :all)
          expect(described_class.class_variable_get(:@@files)).to have_key('counter')
          expect(described_class.class_variable_get(:@@files)).to have_key('gauge_all')
        end
      end

      describe 'PID changed' do
        let(:new_pid) { pid - 1 }

        before do
          allow(Process).to receive(:pid).and_return(new_pid)
        end

        it 'initializing gauge MmapValue object type keeps old file data' do
          described_class.new(:gauge, :gauge, 'gauge', {}, :all)

          expect(described_class.class_variable_get(:@@files)).not_to have_key('counter')
          expect(described_class.class_variable_get(:@@files)).to have_key('gauge_all')
        end

        it 'updates pid' do
          expect { described_class.new(:gauge, :gauge, 'gauge', {}, :all) }
            .to change { described_class.class_variable_get(:@@pid) }.from(pid).to(new_pid)
        end

        it 'reinitialize restores all used file references and resets data' do
          counter.increment
          old_value = counter.get

          described_class.reinitialize_on_pid_change

          expect(described_class.class_variable_get(:@@files)).to have_key('counter')
          expect(described_class.class_variable_get(:@@files)).to have_key('gauge_all')
          expect(counter.get).not_to eq(old_value)
        end
      end
    end
  end
end
