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

      context 'locked by another process' do
        before do
          allow(Process).to receive(:pid).and_return(Process.pid - 1)
          subject.lock_to_process

          allow(Process).to receive(:pid).and_call_original
        end

        it 'lock is present' do
          expect(subject.locked_to_process?).to be_truthy
        end

        it 'current process is not the lock owner' do
          expect(subject.lock_owner?).to be_falsey
        end
      end
    end
  end
end