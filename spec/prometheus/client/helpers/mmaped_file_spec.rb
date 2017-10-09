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

  context 'File does not exist' do
    it 'creates and initializes file correctly' do
      described_class.open(filename)

      expect(File.exist?(filename)).to be_truthy
    end
  end
end