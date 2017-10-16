require 'spec_helper'
require 'prometheus/client/helper/mmaped_file'

describe Prometheus::Client::Helper::MmapedFile do
  let(:filename) { Dir::Tmpname.create('mmaped_file_') {} }

  after do
    File.delete(filename) if File.exist?(filename)
  end

  describe '.open_readonly' do
    it 'initialize PRIVATE mmaped file read only' do
      expect(described_class).to receive(:new).with(filename, 'r', Mmap::MAP_PRIVATE).and_call_original

      expect(described_class.open_readonly(filename)).to be_instance_of(described_class)
    end
  end

  describe '.open' do
    it 'initialize PRIVATE mmaped file read only' do
      expect(described_class).to receive(:new).with(filename, 'rw', Mmap::MAP_SHARED).and_call_original

      expect(described_class.open(filename)).to be_instance_of(described_class)
    end
  end

  context 'file does not exist' do
    let (:subject) { described_class.open(filename) }
    it 'creates and initializes file correctly' do
      expect(File.exist?(filename)).to be_falsey

      subject

      expect(File.exist?(filename)).to be_truthy
    end

    it 'creates a file with minimum initial size' do
      expect(File.size(subject.filepath)).to eq(subject.send(:initial_mmap_file_size))
    end

    context 'when initial mmap size is larger' do
      let (:initial_mmap_file_size) { 9999 }
      before do
        allow_any_instance_of(described_class).to receive(:initial_mmap_file_size).and_return(initial_mmap_file_size)
      end

      it 'creates a file with increased minimum initial size' do
        expect(File.size(subject.filepath)).to eq(initial_mmap_file_size)
      end
    end

    describe '#locked_to_process?' do
      it 'not locked' do
        expect(subject.locked_to_process?).to be_falsey
      end

      context 'locked in current process' do
        before do
          subject.lock_to_process
        end

        it 'lock is present' do
          expect(subject.locked_to_process?).to be_truthy
        end

        it 'current process is the lock owner' do
          expect(subject.lock_owner?).to be_truthy
        end

        it 'file unlocked is no longer locked' do
          expect(subject.locked_to_process?).to be_truthy

          subject.unlock

          expect(subject.locked_to_process?).to be_falsey
        end
      end

      context 'locked by another process that is alive' do
        let(:other_pid) { Process.pid - 1 }
        before do
          allow(Process).to receive(:pid).and_return(other_pid)
          subject.lock_to_process

          allow(Process).to receive(:pid).and_call_original
          allow(Process).to receive(:getpgid).with(other_pid)
        end

        it 'lock is present' do
          expect(subject.pid).to eq(other_pid)
          expect(subject.locked_to_process?).to be_truthy
        end

        it 'current process is not the lock owner' do
          expect(subject.lock_owner?).to be_falsey
        end
      end

      context 'locked by another process that no longer is alive' do
        let(:other_pid) { Process.pid - 1 }
        before do
          allow(Process).to receive(:pid).and_return(other_pid)
          subject.lock_to_process

          allow(Process).to receive(:pid).and_call_original
          allow(Process).to receive(:getpgid).with(other_pid).and_raise(Errno::ESRCH)
        end

        it 'lock is discarded' do
          expect(subject.pid).to eq(other_pid)
          expect(subject.locked_to_process?).to be_falsey
        end

        it 'current process is not the lock owner' do
          expect(subject.lock_owner?).to be_falsey
        end
      end
    end
  end

  describe '.ensure_process_exclusive_file' do
    let(:tmpdir) { Dir.mktmpdir('mmaped_file') }
    let(:pid) { 'pid' }

    before do
      allow(Prometheus::Client.configuration).to receive(:multiprocess_files_dir).and_return(tmpdir)
      allow(Prometheus::Client.configuration).to receive(:pid_provider).and_return(pid.method(:to_s))
    end

    context 'when there are no files for current pid' do
      it 'provides first possible filename' do
        expect(described_class.ensure_process_exclusive_file('mmaped_file'))
          .to match(/.*mmaped_file_pid-0\.db/)
      end

      it 'provides first possible filename for two invocations' do
        expect(described_class.ensure_process_exclusive_file('mmaped_file'))
          .to match(/.*mmaped_file_pid-0\.db/)

        expect(described_class.ensure_process_exclusive_file('mmaped_file'))
          .to match(/.*mmaped_file_pid-0\.db/)
      end
    end

    context 'when first possible file exists for current file ID' do
      let(:other_pid) { Process.pid - 1 }
      let(:first_mmaped_file) { described_class.ensure_process_exclusive_file('mmaped_file') }
      before do
        allow(Process).to receive(:pid).and_return(other_pid)

        first_mmaped_file

        allow(Process).to receive(:pid).and_call_original
      end

      context 'other process no longer exists' do
        before do
          allow(Process).to receive(:getpgid).with(other_pid).and_raise(Errno::ESRCH)
        end

        it 'provides first possible filename discarding the lock' do
          expect(described_class.open_readonly(first_mmaped_file).pid).to eq(other_pid)

          expect(described_class.ensure_process_exclusive_file('mmaped_file'))
            .to match(/.*mmaped_file_pid-0\.db/)

          expect(described_class.open_readonly(first_mmaped_file).pid).to eq(Process.pid)
        end

        it 'provides first possible filename for two invocations' do
          expect(described_class.open_readonly(first_mmaped_file).pid).to eq(other_pid)

          expect(described_class.ensure_process_exclusive_file('mmaped_file'))
            .to match(/.*mmaped_file_pid-0\.db/)

          expect(described_class.ensure_process_exclusive_file('mmaped_file'))
            .to match(/.*mmaped_file_pid-0\.db/)

          expect(described_class.open_readonly(first_mmaped_file).pid).to eq(Process.pid)
        end
      end

      context 'other process is alive' do
        before do
          allow(Process).to receive(:getpgid).with(other_pid)
        end

        it 'provides second possible filename' do
          expect(described_class.ensure_process_exclusive_file('mmaped_file'))
            .to match(/.*mmaped_file_pid-1\.db/)
        end

        it 'provides second possible filename for two invocations' do
          expect(described_class.ensure_process_exclusive_file('mmaped_file'))
            .to match(/.*mmaped_file_pid-1\.db/)

          expect(described_class.ensure_process_exclusive_file('mmaped_file'))
            .to match(/.*mmaped_file_pid-1\.db/)
        end
      end
    end
  end
end
